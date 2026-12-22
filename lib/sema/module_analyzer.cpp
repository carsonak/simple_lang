/// @file
/// @brief The passes over one module.

#include "bounds.hpp"
#include "calls.hpp"
#include "intrinsics.hpp"
#include "module_analyzer.hpp"
#include "interface_values.hpp"
#include "unused_names.hpp"
#include "operator_methods.hpp"
#include "syntax_queries.hpp"

#include "slang/hir/packed.hpp"
#include "borrow_check.hpp"
#include "ownership.hpp"
#include "type_check.hpp"
#include "slang/support/format.hpp"

#include "slang/support/logger.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

namespace slang::sema {

using namespace slang::hir;

ModuleAnalyzer::ModuleAnalyzer(std::string_view module_name,
                               diag::DiagnosticEngine& diag,
                               support::Logger* logger,
                               support::TargetInfo target)
    : TypeQueries(diag, logger)
{
    mod_.name = std::string(module_name);
    target_info_ = std::move(target);
    cur_target_features_ = target_info_.features;
}

HirModule ModuleAnalyzer::run(std::span<const ast::Program* const> programs,
                              std::span<const ImportedModule> imports)
{
    support::ScopedPhaseTimer timer(logger_, support::LogCategory::Sema,
                                    "analyze_module");
    cached_foreign_summaries_.clear();
    for (const auto& imp : imports) {
        if (imp.is_foreign && !imp.need_bodies && imp.cached_summary != nullptr) {
            for (const auto& [fn_name, sum] : *imp.cached_summary)
                cached_foreign_summaries_[fn_name] = sum;
        }
    }
    pass1_index_symbols(programs, imports);
    InterfaceValues(*this).check_fits_blocks(programs, imports);
    OperatorMethods operators(*this);
    operators.check_declared(struct_decls_, struct_name_to_type_);
    operators.check_declared(enum_decls_, enum_name_to_type_);
    pass2_lower_bodies();
    UnusedNames(*this).report(programs, imports);
    check_finite_layouts();
    check_packed_structs();
    check_types(
        mod_,
        [this](TypeId actual, TypeId expected) {
            return is_type_compatible(actual, expected);
        },
        diag_);
    check_ownership(mod_, diag_);
    check_borrows(mod_, diag_);
    propagate_call_graph_effects();
    return std::move(mod_);
}

void
ModuleAnalyzer::check_generics(std::span<const ast::Program* const> programs,
                               std::span<const ImportedModule> imports)
{
    pass1_index_symbols(programs, imports);
    const std::size_t signature_work = pending_mono_funs_.size();
    Bounds(*this).check_generic_types();
    Bounds(*this).check_generic_functions();
    Bounds(*this).check_concrete_defaults();
    check_types(
        mod_,
        [this](TypeId actual, TypeId expected) {
            return is_type_compatible(actual, expected);
        },
        diag_);
    pending_mono_funs_.resize(signature_work);
}

void ModuleAnalyzer::pass2_lower_bodies()
{
    // Snapshot initial concrete functions (monomorphized functions may append).
    std::vector<std::string> concrete_names;
    for (const auto& [name, sig] : fn_sigs_) {
        if (sig.is_generic || sig.ast == nullptr || sig.ast->body == nullptr)
            continue;
        // A method of a type made for the signature of an interface, such as
        // `Result![Self, E]`, stands for the method of every type that fits.
        const auto env = method_type_envs_.find(name);
        if (env != method_type_envs_.end() &&
            std::ranges::any_of(env->second, [this](const auto& entry) {
                return Bounds(*this).mentions_param(entry.second);
            }))
            continue;
        concrete_names.push_back(name);
    }

    for (const std::string& name : concrete_names) {
        const auto& sig = fn_sigs_.at(name);
        if (const auto sum_it = cached_foreign_summaries_.find(name);
            sum_it != cached_foreign_summaries_.end() && sig.ast != nullptr) {
            HirFunction fn;
            fn.name = name;
            fn.module = sig.module_prefix;
            fn.is_pub = sig.ast->is_pub;
            fn.is_extern = sig.ast->is_extern;
            fn.is_cached_foreign = true;
            fn.allocates = sum_it->second.allocates;
            fn.is_suspending = sum_it->second.is_suspending;
            fn.has_loop = sum_it->second.has_loop;
            fn.hides_region = sum_it->second.hides_region;
            fn.ret_type = sig.ret_type;
            fn.span = sig.ast->span;
            for (std::size_t i = 0; i < sig.ast->params.size(); ++i) {
                fn.locals.push_back(HirLocal{
                    .id = static_cast<LocalId>(i),
                    .name = std::string(sig.ast->params[i].name),
                    .type = sig.param_types[i],
                    .is_const = true,
                    .is_param = true,
                    .span = sig.ast->params[i].span,
                });
                fn.params.push_back(static_cast<LocalId>(i));
            }
            mod_.functions.push_back(std::move(fn));
            continue;
        }
        const auto env_it = method_type_envs_.find(name);
        // So that the ownership in a default is checked without a call, too.
        for (std::size_t i = 0; i < sig.ast->params.size(); ++i) {
            if (default_reads_params(*sig.ast, i))
                (void)Calls(*this).declare_default(name, i);
        }
        lower_function(name, sig.ast, sig.owner_struct,
                       env_it != method_type_envs_.end()
                           ? env_it->second
                           : std::map<std::string, TypeId>{},
                       false);
    }

    // Also emit declarations for extern "C" and @[intrinsic] functions.
    for (const auto& [name, sig] : fn_sigs_) {
        if (!sig.is_generic && sig.ast != nullptr &&
            sig.ast->body == nullptr) {
            declare_bodyless(name);
        }
    }

    // Drain worklist of monomorphized generic functions (may discover transitive instantiations).
    // Interface patterns on an `Any` need the methods of every type that
    // fits and is put in one; making them may put more types in an `Any`.
    std::size_t idx = 0;
    // A method may be asked for twice, for example a bounded `fmt` that its
    // instance makes and that a use asks for again; it is made once.
    std::set<std::string> made;
    do {
        while (idx < pending_mono_funs_.size()) {
            const auto item = pending_mono_funs_[idx++];
            if (!made.insert(item.canonical_name).second)
                continue;
            if (item.ast != nullptr && item.ast->body == nullptr)
                declare_bodyless(item.canonical_name);
            if (item.ast != nullptr && item.ast->body != nullptr) {
                requested_at_ = item.requested_at;
                lower_function(item.canonical_name, item.ast, item.owner_struct,
                               item.type_env, true);
                requested_at_.reset();
            }
        }
    } while (InterfaceValues(*this).close_any_fits());
}

namespace {

/// @brief Finds a struct whose fields may be stored in another order than
///        declared, in a type that crosses to another language: the other
///        language reads the fields where it declared them.
/// @param mod The module, for its types and structs.
/// @param type A parameter or result type of an `extern` function.
/// @return The struct, through pointers and arrays, or kInvalidTypeId.
TypeId reorderable_struct(const HirModule& mod, TypeId type)
{
    const auto& kind = mod.types.get(type).kind;
    if (const auto* p = std::get_if<PointerType>(&kind))
        return reorderable_struct(mod, p->pointee);
    if (const auto* a = std::get_if<ArrayType>(&kind))
        return reorderable_struct(mod, a->elem);
    const auto* st = std::get_if<StructType>(&kind);
    if (st == nullptr)
        return kInvalidTypeId;
    const HirStruct& hs = mod.structs[st->struct_id];
    return hs.keeps_order || hs.is_packed ? kInvalidTypeId : type;
}

} // namespace

void ModuleAnalyzer::declare_bodyless(const std::string& name)
{
    const FnSig& sig = fn_sigs_.at(name);
    const auto mark =
        std::ranges::find(sig.ast->attrs, "intrinsic", &ast::Attribute::name);
    if (!sig.ast->is_extern && mark == sig.ast->attrs.end())
        return;
    HirFunction fn;
    fn.name = name;
    fn.module = sig.module_prefix;
    fn.is_pub = sig.ast->is_pub;
    fn.is_extern = sig.ast->is_extern;
    if (mark != sig.ast->attrs.end()) {
        fn.intrinsic_name = std::string(mark->arg);
        validate_intrinsic_signature(*this, sig, fn.intrinsic_name,
                                     requested_at_.value_or(sig.ast->span));
    }
    fn.ret_type = sig.ret_type;
    fn.span = sig.ast->span;
    if (sig.ast->is_extern) {
        const auto check = [this](TypeId type, source::SourceSpan span) {
            const TypeId reordered = reorderable_struct(mod_, type);
            if (reordered == kInvalidTypeId)
                return;
            const std::string type_name = mod_.types.to_string(reordered);
            report_once(Code::S0065,
                        support::format("'{}' is passed to another language, but "
                                        "its fields may be stored in any order",
                                        type_name),
                        span, support::format("mark '{}' with '@[layout(c)]'", type_name));
        };
        check(sig.ret_type, sig.ast->span);
        for (std::size_t i = 0; i < sig.ast->params.size(); ++i)
            check(sig.param_types[i], sig.ast->params[i].span);
    }
    for (std::size_t i = 0; i < sig.ast->params.size(); ++i) {
        fn.locals.push_back(HirLocal{
            .id = static_cast<LocalId>(i),
            .name = std::string(sig.ast->params[i].name),
            .type = sig.param_types[i],
            .is_const = true,
            .is_param = true,
            .span = sig.ast->params[i].span,
        });
        fn.params.push_back(static_cast<LocalId>(i));
    }
    mod_.functions.push_back(std::move(fn));
}

void
ModuleAnalyzer::lower_function(const std::string& canonical_name,
                               const ast::FunDecl* decl,
                               const std::string& owner_struct,
                               const std::map<std::string, TypeId>& type_env,
                               bool is_monomorphized)
{
    const auto& sig = fn_sigs_.at(canonical_name);
    HirFunction fn;
    fn.name = canonical_name;
    fn.is_pub = decl->is_pub;
    fn.is_extern = decl->is_extern;
    for (const auto& attr : decl->attrs) {
        if (attr.name == "inline")
            fn.is_inline = true;
        else if (attr.name == "noinline")
            fn.is_noinline = true;
        else if (attr.name == "no_profile")
            fn.is_no_profile = true;
        else if (attr.name == "intrinsic")
            fn.intrinsic_name = std::string(attr.arg);
        else if (attr.name == "test")
            fn.is_test = true;
        else if (attr.name == "traps")
            fn.traps = std::string(attr.arg);
        else if (attr.name == "target_feature") {
            std::string bad;
            if (auto feats =
                    support::parse_target_feature_list(attr.arg, bad)) {
                for (std::string& f : *feats) {
                    if (!std::ranges::contains(fn.target_features, f))
                        fn.target_features.push_back(std::move(f));
                }
            }
        }
    }
    if (fn.is_test && sig.ret_type != mod_.types.void_ty() &&
        sig.ret_type != mod_.types.error_ty() &&
        !result_error_type(sig.ret_type))
        diag_.report(Code::S0045,
                     support::format("a test returns nothing or a Result, not '{}'",
                                     mod_.types.to_string(sig.ret_type)),
                     decl->span);
    fn.is_monomorphized = is_monomorphized;
    // A method of `Box![i64]` exists only where a program uses that type.
    fn.is_instance = is_monomorphized || !type_env.empty();
    fn.ret_type = sig.ret_type;
    fn.span = decl->span;

    cur_unsafe_ = std::ranges::any_of(
        decl->attrs, [](const auto& a) { return a.name == "unsafe"; });
    cur_target_features_ = target_info_.features;
    for (const std::string& f : fn.target_features)
        cur_target_features_.insert(f);
    cur_fn_ = &fn;
    cur_decl_ = decl;
    cur_declares_return_ = decl->ret_type != nullptr;
    cur_owner_struct_ = owner_struct;
    cur_module_prefix_ = sig.module_prefix;
    cur_type_env_ = &type_env;
    scopes_.clear();
    local_states_.clear();
    cur_region_depth_ = 0;
    active_regions_.clear();

    push_scope({}, false, false, std::nullopt);
    for (std::size_t i = 0; i < decl->params.size(); ++i) {
        const auto& p = decl->params[i];
        const TypeId pty = sig.param_types[i];
        const LocalId lid =
            declare_local(p.name, pty, true, true, p.span, std::nullopt,
                          std::nullopt, std::nullopt);
        local_states_[lid].is_lent = i < sig.lent_params.size() && sig.lent_params[i];
        fn.params.push_back(lid);
    }
    for (const ast::Param& later : sig.later_params) {
        // Declared so that the name does not mean something else, but without a
        // value.
        const LocalId lid =
            declare_local(later.name, mod_.types.void_ty(), true, true,
                          later.span, std::nullopt, std::nullopt, std::nullopt);
        local_states_[lid].unusable = why_unusable(sig.later_params, later);
    }

    left_out_branch_ = false;
    fn.body = lower_block(decl->body, {}, false, false, std::nullopt,
                          nullptr);
    // Where `if T fits I` left code out, the generic body is what counts.
    if (!left_out_branch_)
        UnusedNames(*this).note_params(*decl, fn);
    pop_scope();

    cur_fn_ = nullptr;
    cur_decl_ = nullptr;
    fn.module = cur_module_prefix_;
    cur_module_prefix_.clear();
    cur_type_env_ = nullptr;
    mod_.functions.push_back(std::move(fn));
}

void ModuleAnalyzer::check_packed_structs()
{
    for (const HirStruct& owner : mod_.structs) {
        if (!owner.is_packed)
            continue;
        for (const HirStructField& field : owner.fields) {
            if (field.type != mod_.types.error_ty() &&
                !plain_bits(mod_, field.type).has_value())
                report_once(
                    Code::S0053,
                    support::format("field '{}' of a packed struct cannot be a "
                                    "'{}'",
                                    field.name,
                                    mod_.types.to_string(field.type)),
                    field.span,
                    "only integers, 'bool', floats and other packed structs "
                    "are plain bits");
        }
    }
}

void ModuleAnalyzer::require_address(const HirExpr& place)
{
    if (packed_owner(mod_, place) != nullptr)
        report_once(Code::S0054,
                    "a field of a packed struct has no address: it may start "
                    "inside a byte",
                    place.span, "copy it to a variable first");
}

void ModuleAnalyzer::check_finite_layouts()
{
    enum class Mark : std::uint8_t { White, Grey, Black };
    std::unordered_map<TypeId, Mark> marks;
    auto visit = [this, &marks](auto&& self, TypeId id) -> void {
        const auto kind = mod_.types.get(id).kind;
        const bool nominal = std::holds_alternative<StructType>(kind) ||
                             std::holds_alternative<EnumType>(kind);
        if (nominal) {
            Mark& mark = marks[id];
            if (mark == Mark::Black)
                return;
            if (mark == Mark::Grey) {
                diag_.report(
                    Code::S0021,
                    support::format("type '{}' contains itself by value and has infinite size",
                                mod_.types.to_string(id)),
                    type_decl_span(mod_.types.to_string(id)),
                    "store the recursive part behind a pointer or a collection such as Vec");
                mark = Mark::Black;
                return;
            }
            mark = Mark::Grey;
        }
        if (const auto* st = std::get_if<StructType>(&kind)) {
            for (const auto& f : mod_.structs[st->struct_id].fields)
                self(self, f.type);
        } else if (const auto* et = std::get_if<EnumType>(&kind)) {
            for (const auto& v : mod_.enums[et->enum_id].variants) {
                for (const TypeId p : v.payload)
                    self(self, p);
            }
        } else if (const auto* ar = std::get_if<ArrayType>(&kind)) {
            self(self, ar->elem);
        } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
            for (const TypeId el : tt->elems)
                self(self, el);
        } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
            for (const TypeId m : ut->members)
                self(self, m);
        }
        if (nominal)
            marks[id] = Mark::Black;
    };
    for (const auto& [name, id] : struct_name_to_type_)
        visit(visit, id);
    for (const auto& [name, id] : enum_name_to_type_)
        visit(visit, id);
}

void ModuleAnalyzer::propagate_call_graph_effects()
{
    std::unordered_map<std::string, std::size_t> name_to_idx;
    for (std::size_t i = 0; i < mod_.functions.size(); ++i)
        name_to_idx[mod_.functions[i].name] = i;

    // Runtime functions that may suspend the running coroutine.
    static constexpr std::array<std::string_view, 5> kSuspendingExterns{
        "slang_rt_coro_yield", "slang_rt_mutex_lock", "slang_rt_sem_acquire",
        "slang_rt_wg_wait", "slang_rt_poll_wait"};
    for (const std::string_view name : kSuspendingExterns) {
        if (const auto it = name_to_idx.find(std::string(name));
            it != name_to_idx.end()) {
            mod_.functions[it->second].is_suspending = true;
        }
    }

    const auto spread = [&](const auto& edges, bool HirFunction::*effect) {
        bool changed = true;
        while (changed) {
            changed = false;
            for (auto& fn : mod_.functions) {
                const auto it = edges.find(fn.name);
                if (fn.*effect || it == edges.end())
                    continue;
                for (const std::string& callee : it->second) {
                    const auto cit = name_to_idx.find(callee);
                    if (cit != name_to_idx.end() &&
                        mod_.functions[cit->second].*effect) {
                        fn.*effect = true;
                        changed = true;
                        break;
                    }
                }
            }
        }
    };
    spread(ctor_edges_, &HirFunction::allocates);

    // Dropping a `Task` (cancel-on-drop) or a type with a suspending `drop`
    // may suspend, so include those drop paths in the suspending fixpoint.
    const auto type_drop_suspends = [&](auto& self, TypeId id,
                                        std::set<TypeId>& seen) -> bool {
        if (id == kInvalidTypeId || !seen.insert(id).second)
            return false;
        const auto& kind = mod_.types.get(id).kind;
        if (std::holds_alternative<TaskType>(kind))
            return true;
        if (const auto* st = std::get_if<StructType>(&kind)) {
            const HirStruct& hs = mod_.structs[st->struct_id];
            if (!hs.drop_fn_name.empty()) {
                if (const auto it = name_to_idx.find(hs.drop_fn_name);
                    it != name_to_idx.end() &&
                    mod_.functions[it->second].is_suspending)
                    return true;
            }
            for (const auto& f : hs.fields) {
                if (self(self, f.type, seen))
                    return true;
            }
            return false;
        }
        if (const auto* en = std::get_if<EnumType>(&kind)) {
            const HirEnum& he = mod_.enums[en->enum_id];
            for (const auto& v : he.variants) {
                for (const TypeId p : v.payload) {
                    if (self(self, p, seen))
                        return true;
                }
            }
            return false;
        }
        if (const auto* ar = std::get_if<ArrayType>(&kind))
            return self(self, ar->elem, seen);
        if (const auto* tt = std::get_if<TupleType>(&kind)) {
            for (const TypeId el : tt->elems) {
                if (self(self, el, seen))
                    return true;
            }
            return false;
        }
        if (const auto* ut = std::get_if<UnionType>(&kind)) {
            for (const TypeId m : ut->members) {
                if (self(self, m, seen))
                    return true;
            }
            return false;
        }
        return false;
    };

    for (bool more = true; more;) {
        more = false;
        spread(call_edges_, &HirFunction::is_suspending);
        for (auto& fn : mod_.functions) {
            if (fn.is_suspending || fn.is_extern || fn.body == nullptr)
                continue;
            for (const HirLocal& loc : fn.locals) {
                if (!loc.needs_drop)
                    continue;
                std::set<TypeId> seen;
                if (type_drop_suspends(type_drop_suspends, loc.type, seen)) {
                    fn.is_suspending = true;
                    more = true;
                    break;
                }
            }
        }
    }

    for (const auto& fn : mod_.functions) {
        if (const auto sit = fn_sigs_.find(fn.name); sit != fn_sigs_.end())
            sit->second.is_suspending = fn.is_suspending;
    }
}

} // namespace slang::sema
