/// @file
/// @brief Calls of functions, methods, constructors, and enum variants.

#include "arguments.hpp"
#include "integer_methods.hpp"
#include "lengths.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "syntax_queries.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// @brief Finds the first option of a call, in `f@(name: value)(...)`, that
///        calls do not have or that is written twice.
/// @param options Options in the order written.
/// @return The option, or null when all are right.
const ast::CallOption* wrong_option(std::span<const ast::CallOption> options)
{
    for (std::size_t i = 0; i < options.size(); ++i) {
        if (options[i].name != "region" || i > 0)
            return &options[i];
    }
    return nullptr;
}

/// @brief Returns how a program calls a function: a constructor by its type.
/// @param target Canonical name, such as `std.collections.Vec.new`.
/// @param name Its own name.
/// @return Part of @p target, or @p name.
std::string_view shown_name(std::string_view target, std::string_view name)
{
    if (name != "new" && target != "std.core.String.of")
        return name;
    target.remove_suffix(name.size() + 1);
    // An instance is named after its type arguments too.
    target = target.substr(0, target.find("__"));
    return target.substr(target.rfind('.') + 1);
}

/// @brief Tells whether a function makes a value of the type that it belongs to.
/// @param sig Its signature.
/// @param types Table with the types in it.
/// @return `true` for `new`, and for any other function without `self` that
///         returns `Self`, such as `Vec.from`.
bool is_constructor(const FnSig& sig, const TypeTable& types)
{
    if (sig.ast == nullptr || sig.owner_struct.empty() ||
        std::ranges::any_of(sig.ast->params, &ast::Param::is_self))
        return false;
    const auto& made = types.get(sig.ret_type).kind;
    if (const auto* st = std::get_if<StructType>(&made))
        return st->name == sig.owner_struct;
    const auto* en = std::get_if<EnumType>(&made);
    return en != nullptr && en->name == sig.owner_struct;
}

} // namespace

std::unique_ptr<HirExpr>
ModuleAnalyzer::region_of_construction(const std::string& ctor,
                                       source::SourceSpan span)
{
    ctor_edges_[cur_fn_->name].insert(ctor);
    HirCall region;
    region.callee_name = "__slang_active_region";
    return std::make_unique<HirExpr>(HirExpr{
        .type = mod_.types.raw_ptr_ty(),
        .span = span,
        .kind = std::move(region),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_default(const FnSig& callee, std::size_t index)
{
    const ast::Param& param = callee.ast->params[index];
    const TypeId type = callee.param_types[index];
    if (default_reads_params(*callee.ast, index)) {
        HirCall call;
        call.callee_name = declare_default(callee.name, index);
        const FnSig& computes = fn_sigs_.at(call.callee_name);
        for (std::size_t i = 0; i < index; ++i) {
            call.args.push_back(std::make_unique<HirExpr>(HirExpr{
                .type = computes.param_types[i],
                .span = param.default_value->span,
                .kind = HirArgumentRef{.index = static_cast<std::uint32_t>(i),
                                       .is_lent = computes.lent_params[i]},
            }));
        }
        call_edges_[cur_fn_->name].insert(call.callee_name);
        return std::make_unique<HirExpr>(
            HirExpr{.type = type,
                    .span = param.default_value->span,
                    .kind = std::move(call)});
    }
    const ScopedModulePrefix in_module(cur_module_prefix_,
                                       callee.module_prefix);
    static const std::map<std::string, TypeId> kNoParams;
    const auto env = method_type_envs_.find(callee.name);
    const auto* outer_env = std::exchange(
        cur_type_env_, env != method_type_envs_.end() ? &env->second
                                                      : &kNoParams);
    auto outer_owner = std::exchange(cur_owner_struct_, callee.owner_struct);
    auto outer_scopes = std::exchange(scopes_, {});
    const bool outer_unsafe = std::exchange(
        cur_unsafe_,
        std::ranges::any_of(callee.ast->attrs, [](const auto& attr) {
            return attr.name == "unsafe";
        }));
    auto lowered = lower_expr(param.default_value, type);
    cur_unsafe_ = outer_unsafe;
    scopes_ = std::move(outer_scopes);
    cur_owner_struct_ = std::move(outer_owner);
    cur_type_env_ = outer_env;
    return lowered;
}

bool ModuleAnalyzer::returns_held(const FnSig& sig) const
{
    const auto env = method_type_envs_.find(sig.name);
    if (sig.ast == nullptr || env == method_type_envs_.end() ||
        env->second.empty() ||
        !is_made_of_params(sig.ast->ret_type, env->second))
        return false;
    // A method of an interface could return a view into what it is called on.
    const auto is_plain = [](const ast::GenericParam& param) {
        return std::ranges::all_of(param.bounds, [](const ast::TypeNode* b) {
            const auto* named = std::get_if<ast::NamedType>(&b->kind);
            return named != nullptr && named->path.size() == 1 &&
                   (named->path[0] == "usize" ||
                    builtin_bound(named->path[0]).has_value());
        });
    };
    if (!std::ranges::all_of(sig.ast->generics, is_plain))
        return false;
    const std::string owner = sig.owner_struct.substr(0, sig.owner_struct.find("__"));
    if (const auto st = struct_decls_.find(owner); st != struct_decls_.end())
        return std::ranges::all_of(st->second->generics, is_plain);
    const auto en = enum_decls_.find(owner);
    return en == enum_decls_.end() ||
           std::ranges::all_of(en->second->generics, is_plain);
}

std::string ModuleAnalyzer::declare_default(const std::string& function,
                                            std::size_t index)
{
    const FnSig& whole = fn_sigs_.at(function); // std::map: stable reference
    const ast::Param& param = whole.ast->params[index];
    std::string name = support::format("{}$default${}", function, param.name);
    if (fn_sigs_.contains(name))
        return name;

    FnSig sig{
        .name = name,
        .owner_struct = whole.owner_struct,
        .module_prefix = whole.module_prefix,
        .ret_type = whole.param_types[index],
        .later_params = whole.ast->params.subspan(index),
    };
    for (std::size_t i = 0; i < index; ++i) {
        // Read-only, whatever the function itself may do with it.
        const TypeId type = whole.param_types[i];
        const auto kind = mod_.types.get(type).kind;
        const auto* pointer = std::get_if<PointerType>(&kind);
        const auto* slice = std::get_if<SliceType>(&kind);
        const bool is_copied = pointer != nullptr || slice != nullptr ||
                               std::holds_alternative<StrType>(kind);
        sig.lent_params.push_back(!is_copied);
        sig.param_types.push_back(
            pointer != nullptr
                ? mod_.types.intern_pointer(pointer->pointee, false,
                                            pointer->is_region_fat)
            : slice != nullptr ? mod_.types.intern_slice(slice->elem, false)
            : is_copied        ? type
                               : mod_.types.intern_pointer(type, false));
    }
    if (type_holds_reference(mod_, sig.ret_type) &&
        sig.ret_type != mod_.types.error_ty())
        report_once(Code::S0041,
                    support::format("the default of '{}' is computed from another "
                                    "parameter, so it cannot be a '{}', which "
                                    "may hold a reference to it",
                                    param.name,
                                    mod_.types.to_string(sig.ret_type)),
                    param.default_value->span,
                    "use a type that owns its value, or compute it in the body");

    const auto* result = derived_code_.make<ast::Stmt>(
        ast::Stmt{.span = param.default_value->span,
                  .kind = ast::ReturnStmt{.value = param.default_value}});
    ast::FunDecl decl = *whole.ast;
    decl.name = derived_code_.intern(name);
    decl.is_pub = false;
    decl.generics = {};
    decl.params = whole.ast->params.first(index);
    decl.ret_type = param.type;
    decl.span = param.span;
    decl.body = derived_code_.make<ast::BlockStmt>(ast::BlockStmt{
        .label = {},
        .stmts = derived_code_.alloc_span(std::vector{result}),
        .span = param.default_value->span});
    std::vector<ast::Attribute> attrs;
    std::ranges::copy_if(whole.ast->attrs, std::back_inserter(attrs),
                         [](const auto& a) { return a.name == "unsafe"; });
    decl.attrs = derived_code_.alloc_span(attrs);
    sig.ast = derived_code_.make<ast::FunDecl>(decl);

    const auto env = method_type_envs_.find(function);
    auto types = env != method_type_envs_.end()
                     ? env->second
                     : std::map<std::string, TypeId>{};
    method_type_envs_[name] = types;
    pending_mono_funs_.push_back(PendingMonoFun{
        .canonical_name = name,
        .ast = sig.ast,
        .owner_struct = sig.owner_struct,
        .type_env = std::move(types),
        .requested_at = requested_at_,
    });
    fn_sigs_[name] = std::move(sig);
    return name;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::build_direct_call(std::string target,
                                  std::unique_ptr<HirExpr> recv, CallSite site)
{
    if (!site.is_chosen)
        require_visible_method(fn_sigs_.at(target), site.span);
    if (const auto* decl = fn_sigs_.at(target).ast;
        decl != nullptr && has_owner_bounds(*decl) &&
        !meets_owner_bounds(target, site.span))
        return error_expr(site.span);
    if (const auto* decl = fn_sigs_.at(target).ast;
        decl != nullptr &&
        !bind_arguments(site, decl->params, recv != nullptr,
                        shown_name(target, decl->name),
                        derived_code_, diag_))
        return error_expr(site.span);
    if (const FnSig& tmpl = fn_sigs_.at(target); tmpl.is_generic) {
        std::vector<TypeId> gargs;
        if (!site.generic_args.empty()) {
            for (const ast::TypeNode* a : site.generic_args) {
                gargs.push_back(
                    Lengths(*this).argument(a, *cur_type_env_, cur_owner_struct_));
            }
        } else if (auto inferred = infer_generic_args(
                       tmpl.ast->generics, tmpl.ast->params, site,
                       tmpl.ast->name)) {
            gargs = std::move(*inferred);
        } else {
            return error_expr(site.span);
        }
        if (gargs.size() != tmpl.ast->generics.size()) {
            // Reports S0009.
            instantiate_generic_fun(target, gargs, site.span);
            return error_expr(site.span);
        }
        target = instantiate_generic_fun(target, gargs, site.span);
        if (target.empty())
            return error_expr(site.span);
    }

    const FnSig& sig = fn_sigs_.at(target); // std::map: stable reference
    if (sig.ast != nullptr && sig.ast->is_extern)
        (void)require_unsafe("calling an 'extern' function", site.span);
    HirCall hc;
    hc.callee_name = target;
    hc.is_coro_spawn = site.is_coro_spawn;
    hc.returns_nothing = !site.is_coro_spawn && sig.ast != nullptr &&
                         sig.ast->ret_type == nullptr;
    hc.returns_held = !site.is_coro_spawn && returns_held(sig);
    for (const auto& opt : site.options) {
        if (opt.name == "region") {
            hc.region_override = lower_region_option(opt.value);
        }
    }
    // A constructor uses the region its call is written in.
    if (hc.region_override == nullptr && recv == nullptr &&
        !site.is_coro_spawn &&
        is_constructor(sig, mod_.types)) {
        hc.region_override = region_of_construction(target, site.span);
    }

    const std::size_t self_count = recv != nullptr ? 1 : 0;
    if (recv != nullptr)
        hc.args.push_back(pass_receiver(std::move(recv), sig));

    const std::size_t formal_count = sig.param_types.size();
    site.lowered.resize(site.args.size());
    for (std::size_t i = 0; i < site.args.size(); ++i) {
        const std::size_t pi = i + self_count;
        const TypeId pty =
            pi < formal_count ? sig.param_types[pi] : kInvalidTypeId;
        if (site.args[i] == nullptr) {
            hc.args.push_back(lower_default(sig, pi));
            continue;
        }
        // Arguments lowered during inference had no expected type yet.
        hc.args.push_back(site.lowered[i] != nullptr
                              ? wrap_implicit_conversion(
                                    std::move(site.lowered[i]), pty)
                              : lower_expr(site.args[i], pty));
    }
    if (hc.args.size() != formal_count) {
        // Only without a declaration; bind_arguments() has counted others.
        diag_.report(
            Code::S0016,
            support::format("'{}' expects {} argument(s), got {}", target,
                        formal_count - std::min(self_count, formal_count),
                        site.args.size()),
            site.span);
    }
    if (site.is_bound) {
        if (self_count == 1)
            hc.order.push_back(0);
        for (const std::uint32_t i : site.order)
            hc.order.push_back(i + static_cast<std::uint32_t>(self_count));
        // Defaults come last.
        for (std::size_t i = 0; i < site.args.size(); ++i) {
            if (site.args[i] == nullptr)
                hc.order.push_back(
                    static_cast<std::uint32_t>(i + self_count));
        }
        if (std::ranges::is_sorted(hc.order))
            hc.order.clear();
    }

    call_edges_[cur_fn_->name].insert(target);
    return std::make_unique<HirExpr>(HirExpr{
        .type = site.is_coro_spawn ? mod_.types.intern_task(sig.ret_type)
                                   : sig.ret_type,
        .span = site.span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::pass_receiver(std::unique_ptr<HirExpr> recv, const FnSig& sig)
{
    if (sig.param_types.empty() ||
        std::holds_alternative<PointerType>(
            mod_.types.get(recv->type).kind)) {
        return recv;
    }
    const TypeId self_ty = sig.param_types[0];
    const auto* pt = std::get_if<PointerType>(&mod_.types.get(self_ty).kind);
    if (pt == nullptr)
        return recv;
    const bool is_mut = pt->is_mut;
    const auto span = recv->span;
    if (is_mut)
        OperatorMethods(*this).make_writable(*recv);
    require_address(*recv);
    return std::make_unique<HirExpr>(HirExpr{
        .type = self_ty,
        .span = span,
        .kind = HirAddrOf{.target = std::move(recv), .is_mut = is_mut},
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_constructor_call(const std::string& base, CallSite site)
{
    const ast::StructDecl* decl = struct_decls_.at(base);
    if (!decl->generics.empty()) {
        const auto ctor_it = std::ranges::find_if(
            decl->methods,
            [](const ast::FunDecl* m) { return m->name == "new"; });
        TypeId sty = kInvalidTypeId;
        if (!site.generic_args.empty()) {
            sty = instantiate_generic_struct(
                base, decl, site.generic_args, *cur_type_env_,
                cur_owner_struct_, site.span);
        } else if (ctor_it == decl->methods.end()) {
            diag_.report(
                Code::S0022,
                support::format("the type arguments of '{}' cannot be "
                                "inferred here",
                                decl->name),
                site.span,
                support::format("write '{}![...]()'", decl->name));
            return error_expr(site.span);
        } else if (!bind_arguments(site, (*ctor_it)->params, false, decl->name,
                                   derived_code_, diag_)) {
            return error_expr(site.span);
        } else if (auto inferred = infer_generic_args(
                       decl->generics, (*ctor_it)->params, site,
                       decl->name)) {
            sty = instantiate_generic_struct(base, decl, *inferred,
                                             site.span);
        } else {
            return error_expr(site.span);
        }
        site.generic_args = {};
        return construct(sty, std::move(site));
    }
    return construct(struct_name_to_type_.at(base), std::move(site));
}

bool ModuleAnalyzer::names_type(const ast::Expr* expr)
{
    if (const auto* id = std::get_if<ast::IdentExpr>(&expr->kind))
        return lookup_local(id->name) == nullptr &&
               names_type(id->name, resolve_local_or_qualified(id->name));
    const auto* field = std::get_if<ast::FieldExpr>(&expr->kind);
    const auto* mod =
        field == nullptr ? nullptr
                         : std::get_if<ast::IdentExpr>(&field->target->kind);
    const std::string* imported =
        mod == nullptr || lookup_local(mod->name) != nullptr
            ? nullptr
            : find_import(mod->name, expr->span);
    if (imported == nullptr)
        return false;
    const std::string name = support::format("{}.{}", *imported, field->field);
    return struct_decls_.contains(name) || enum_decls_.contains(name) ||
           alias_decls_.contains(name);
}

bool ModuleAnalyzer::names_type(std::string_view written,
                                const std::string& qualified) const
{
    return struct_decls_.contains(qualified) ||
           enum_decls_.contains(qualified) ||
           alias_decls_.contains(qualified) || written == "Region" ||
           written == "String" || written == "Chan" || written == "Task" ||
           cur_type_env_->contains(std::string(written)) ||
           (written == "Self" && !cur_owner_struct_.empty());
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_type_call(std::span<std::string_view> path,
                                const std::string& qualified, CallSite site)
{
    if (const auto decl = struct_decls_.find(qualified);
        decl != struct_decls_.end())
        return lower_constructor_call(qualified, std::move(site));
    const bool is_chan = path.back() == "Chan";
    if ((is_chan || path.back() == "Task") && site.generic_args.size() != 1) {
        diag_.report(Code::S0022,
                     support::format("'{}' needs the type of its value",
                                     path.back()),
                     site.span,
                     is_chan ? "write 'Chan![T]()'"
                             : "'cor f()' starts a task");
        return error_expr(site.span);
    }
    const ast::TypeNode node{
        .span = site.span,
        .kind = ast::NamedType{.path = path,
                               .generic_args = site.generic_args}};
    const TypeId type = resolve_type(&node, *cur_type_env_, cur_owner_struct_);
    site.generic_args = {};
    return construct(type, std::move(site));
}

std::unique_ptr<HirExpr> ModuleAnalyzer::construct(TypeId type, CallSite site)
{
    if (type == mod_.types.error_ty())
        return error_expr(site.span);
    if (const auto* st =
            std::get_if<StructType>(&mod_.types.get(type).kind)) {
        // `String(text)` is a copy of a text; its other arguments have names.
        const bool copies =
            type == mod_.types.string_ty() && site.args.size() == 1 &&
            !std::holds_alternative<ast::NamedArgExpr>(site.args[0]->kind);
        const std::string ctor =
            support::format("{}.{}", st->name, copies ? "of" : "new");
        site.is_chosen = copies;
        if (fn_sigs_.contains(ctor))
            return build_direct_call(ctor, nullptr, std::move(site));
    }
    const auto& kind = mod_.types.get(type).kind;
    const bool is_chan = std::holds_alternative<ChanType>(kind);
    if (!site.args.empty() &&
        (is_chan || std::holds_alternative<RegionType>(kind))) {
        if (!bind_builtin_arguments(site, {}, {"cap"},
                                    is_chan ? "Chan" : "Region", derived_code_,
                                    diag_))
            return error_expr(site.span);
        HirCall hc;
        hc.callee_name =
            is_chan ? "slang_rt_chan_new" : "slang_rt_region_with_cap";
        hc.args.push_back(lower_expr(site.args[0], mod_.types.usize_ty()));
        cur_fn_->allocates = true;
        return std::make_unique<HirExpr>(HirExpr{
            .type = type, .span = site.span, .kind = std::move(hc)});
    }
    if (!site.args.empty()) {
        const std::string name = mod_.types.to_string(type);
        const bool is_struct =
            std::holds_alternative<StructType>(mod_.types.get(type).kind);
        diag_.report(
            Code::S0016,
            support::format("'{}' has no 'new', so '{}()' takes no arguments",
                            name, name),
            site.span,
            is_struct ? "name the fields: 'Type.{ field: value }'"
                      : "write the value itself, or convert it with 'as'");
        for (const ast::Expr* arg : site.args)
            lower_expr(arg, kInvalidTypeId);
        return error_expr(site.span);
    }
    return zero_value(type, site.span);
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_variant_call(TypeId ety, std::string_view variant,
                                   std::span<const ast::Expr*> args,
                                   source::SourceSpan span)
{
    const auto* et = std::get_if<EnumType>(&mod_.types.get(ety).kind);
    if (et == nullptr)
        return nullptr;
    const std::uint32_t eid = et->enum_id;
    const auto& variants = mod_.enums[eid].variants;
    const auto it = std::ranges::find_if(
        variants,
        [variant](const HirEnumVariant& v) { return v.name == variant; });
    if (it == variants.end())
        return nullptr;
    // Copy: lowering arguments can instantiate enums and move this storage.
    const HirEnumVariant v = *it;
    if (args.size() != v.payload.size()) {
        diag_.report(
            Code::S0016,
            support::format("variant '{}' expects {} value(s), got {}", v.name,
                        v.payload.size(), args.size()),
            span);
    }
    HirEnumLit hel{.enum_id = eid, .variant_index = v.tag, .payload = {}};
    for (std::size_t i = 0; i < args.size() && i < v.payload.size(); ++i)
        hel.payload.push_back(lower_expr(args[i], v.payload[i]));
    return std::make_unique<HirExpr>(HirExpr{
        .type = ety,
        .span = span,
        .kind = std::move(hel),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_call_expr(const ast::CallExpr& call, TypeId expected,
                                source::SourceSpan span, bool is_coro_spawn)
{
    if (const ast::CallOption* opt = wrong_option(call.options))
        report_once(Code::S0050,
                    opt->name == "region"
                        ? std::string("the option 'region' is given twice")
                        : support::format("a call has no option '{}'",
                                          opt->name),
                    opt->span, "the only one is 'region', as in "
                               "'f@(region: r)(...)'");
    if (const auto* id = std::get_if<ast::IdentExpr>(&call.callee->kind)) {
        if (auto e = lower_named_call(*id, call, span, is_coro_spawn))
            return e;
        if (auto e = lower_builtin_call(*id, call, span))
            return e;
        if (auto e = lower_raw_memory_call(*id, call, span))
            return e;
        if (id->name == "drop" && call.args.size() == 1)
            return lower_drop_call(call, span);
    }
    if (const auto* fld = std::get_if<ast::FieldExpr>(&call.callee->kind)) {
        if (auto e = lower_field_call(*fld, call, expected, span,
                                      is_coro_spawn))
            return e;
    }
    return lower_value_call(call, span, is_coro_spawn);
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_named_call(const ast::IdentExpr& id,
                                 const ast::CallExpr& call,
                                 source::SourceSpan span, bool is_coro_spawn)
{
    const std::string sname(id.name);
    const std::string q_sname = resolve_local_or_qualified(sname);
    CallSite site{.args = call.args,
                  .generic_args = id.generic_args,
                  .options = call.options,
                  .span = span,
                  .is_coro_spawn = is_coro_spawn};
    if (lookup_local(sname) == nullptr) {
        if (names_type(sname, q_sname)) {
            std::string_view path = id.name;
            return lower_type_call({&path, 1}, q_sname, std::move(site));
        }
        if (fn_sigs_.contains(q_sname) &&
                   !resolved_consts_.contains(q_sname)) {
            return build_direct_call(q_sname, nullptr, std::move(site));
        }
    }
    return nullptr;
}

std::optional<std::string>
ModuleAnalyzer::infer_owner(const std::string& owner, std::string_view method,
                            CallSite& site)
{
    const auto st = struct_decls_.find(owner);
    const auto en = enum_decls_.find(owner);
    const auto generics = st != struct_decls_.end()   ? st->second->generics
                          : en != enum_decls_.end() ? en->second->generics
                                                    : std::span<ast::GenericParam>{};
    if (generics.empty())
        return owner;
    const auto methods = methods_of(
        owner, st != struct_decls_.end() ? st->second->methods
                                         : en->second->methods);
    const auto called = std::ranges::find(methods, method, &ast::FunDecl::name);
    if (called == methods.end() ||
        std::ranges::any_of((*called)->params, &ast::Param::is_self))
        return owner; // Such as a variant, which finds its type itself.
    const std::string what = support::format(
        "{}.{}",
        st != struct_decls_.end() ? st->second->name : en->second->name, method);
    if (!bind_arguments(site, (*called)->params, false, what, derived_code_,
                        diag_))
        return std::nullopt;
    const auto args =
        infer_generic_args(generics, (*called)->params, site, what);
    if (!args)
        return std::nullopt;
    const TypeId type =
        st != struct_decls_.end()
            ? instantiate_generic_struct(owner, st->second, *args, site.span)
            : instantiate_generic_enum(owner, en->second, *args, site.span);
    if (type == mod_.types.error_ty())
        return std::nullopt;
    const auto& kind = mod_.types.get(type).kind;
    const auto* made = std::get_if<StructType>(&kind);
    return made != nullptr ? made->name : std::get<EnumType>(kind).name;
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_field_call(const ast::FieldExpr& fld,
                                 const ast::CallExpr& call, TypeId expected,
                                 source::SourceSpan span, bool is_coro_spawn)
{
    CallSite site{.args = call.args,
                  .generic_args = fld.generic_args,
                  .options = call.options,
                  .span = span,
                  .is_coro_spawn = is_coro_spawn};
    if (fld.field == "new" && names_type(fld.target)) {
        diag_.report(Code::S0046,
                     "'new' runs when the type is called, not by its name",
                     span, "write 'Type(...)'");
        return error_expr(span);
    }
    // Static struct method `Struct.method(...)` / `mod.Struct![T].method(...)`.
    if (auto st_ref = resolve_static_owner(fld.target)) {
        std::string owner = st_ref->first;
        if (st_ref->second.empty()) {
            const auto made = infer_owner(owner, fld.field, site);
            if (!made)
                return error_expr(span);
            owner = *made;
        } else if (const auto en = enum_decls_.find(owner);
            en != enum_decls_.end()) {
            const TypeId ety = instantiate_generic_enum(
                owner, en->second, st_ref->second, *cur_type_env_,
                cur_owner_struct_, span);
            if (const auto* et =
                    std::get_if<EnumType>(&mod_.types.get(ety).kind))
                owner = et->name;
        } else {
            const TypeId sty = instantiate_generic_struct(
                owner, struct_decls_.at(owner), st_ref->second,
                *cur_type_env_, cur_owner_struct_, span);
            if (const auto* st =
                    std::get_if<StructType>(&mod_.types.get(sty).kind))
                owner = st->name;
        }
        const std::string target =
            support::format("{}.{}", owner, fld.field);
        if (fn_sigs_.contains(target))
            return build_direct_call(target, nullptr, std::move(site));
    }

    if (auto ety =
            resolve_enum_target_type(fld.target, expected, span)) {
        if (*ety == mod_.types.error_ty())
            return error_expr(span);
        if (auto lit =
                lower_variant_call(*ety, fld.field, call.args, span))
            return lit;
    }
    // `mod.fn(args...)` / `mod.Struct(args...)`
    if (const auto* id = std::get_if<ast::IdentExpr>(&fld.target->kind)) {
        const std::string* imported = lookup_local(id->name) == nullptr
                                          ? find_import(id->name, span)
                                          : nullptr;
        if (imported != nullptr) {
            const std::string qname =
                imported_item(*imported, fld.field, fld.target->span);
            if (struct_decls_.contains(qname) || enum_decls_.contains(qname) ||
                alias_decls_.contains(qname)) {
                std::array<std::string_view, 2> path{id->name, fld.field};
                return lower_type_call(path, qname, std::move(site));
            }
            if (fn_sigs_.contains(qname)) {
                return build_direct_call(qname, nullptr,
                                         std::move(site));
            }
        }
        if (auto e = lower_static_builtin_call(*id, fld.field, call, span))
            return e;
    }

    // Receiver method call (`x.norm_sq()`)
    auto recv = lower_name_or_value(fld.target);
    if (auto inner = OperatorMethods(*this).look_inside(recv, fld.field, fld.target->span))
        recv = std::move(inner);
    TypeId recv_ty = recv->type;
    if (const auto* pt =
            std::get_if<PointerType>(&mod_.types.get(recv_ty).kind)) {
        recv_ty = pt->pointee;
    }
    if (auto e = lower_builtin_method(recv, recv_ty, fld.field, call, span))
        return e;
    if (auto e = IntegerMethods(*this).lower(recv, recv_ty, fld, call, span))
        return e;

    if (is_type_param(recv_ty))
        return lower_bound_call(recv_ty, std::move(recv), fld.field,
                                call, span);

    const auto& recv_kind = mod_.types.get(recv_ty).kind;
    std::string owner;
    if (const auto* st = std::get_if<StructType>(&recv_kind))
        owner = st->name;
    else if (const auto* et = std::get_if<EnumType>(&recv_kind))
        owner = et->name;
    if (!owner.empty()) {
        const std::string mname =
            support::format("{}.{}", owner, fld.field);
        if (fn_sigs_.contains(mname)) {
            if (fld.field == "drop") {
                // The owner would run the destructor a second time.
                diag_.report(
                    Code::S0026,
                    "destructors cannot be called as methods", span,
                    "write 'drop(move value)'");
                return error_expr(span);
            }
            return build_direct_call(mname, std::move(recv),
                                     std::move(site));
        }
    }
    return nullptr;
}

std::string ModuleAnalyzer::not_callable(const HirExpr& callee) const
{
    if (callee.type == mod_.types.error_ty() ||
        std::holds_alternative<FunctionType>(mod_.types.get(callee.type).kind))
        return "";
    const auto* name = std::get_if<HirGlobalRef>(&callee.kind);
    if (name == nullptr || name->is_const ||
        callee.type != mod_.types.void_ty())
        return support::format("this value is '{}', not a function, so it cannot "
                               "be called",
                               mod_.types.to_string(callee.type));
    static constexpr std::array<std::string_view, 5> kPrinters{
        "print", "println", "eprint", "eprintln", "dbg"};
    if (std::ranges::find(kPrinters, name->name) != kPrinters.end())
        return "";
    return "this name is not a function, so it cannot be called";
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_value_call(const ast::CallExpr& call,
                                 source::SourceSpan span, bool is_coro_spawn)
{
    auto callee = lower_name_or_value(call.callee);
    if (const std::string why = not_callable(*callee); !why.empty()) {
        report_once(Code::S0013, std::string(why), span);
        callee = error_expr(span);
    }
    HirCall hc;
    hc.is_coro_spawn = is_coro_spawn;
    for (const auto& opt : call.options) {
        if (opt.name == "region") {
            hc.region_override = lower_region_option(opt.value);
        }
    }

    TypeId ret_ty = mod_.types.void_ty();
    if (callee->type == mod_.types.error_ty()) {
        for (const ast::Expr* a : call.args)
            lower_expr(a, kInvalidTypeId);
        return error_expr(span);
    }
    if (const auto* gref = std::get_if<HirGlobalRef>(&callee->kind)) {
        hc.callee_name = gref->name;
        if (gref->name == "dbg") {
            if (call.args.size() != 1) {
                diag_.report(
                    Code::S0016, "dbg() expects exactly 1 argument", span);
                return std::make_unique<HirExpr>(HirExpr{
                    .type = mod_.types.error_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            auto arg = lower_expr(call.args[0], kInvalidTypeId);
            const TypeId arg_ty = arg->type;
            hc.args.push_back(std::move(arg));
            return std::make_unique<HirExpr>(HirExpr{
                .type = arg_ty,
                .span = span,
                .kind = std::move(hc),
            });
        }
        for (const ast::Expr* a : call.args)
            hc.args.push_back(lower_expr(a, kInvalidTypeId));
        hc.returns_nothing =
            !is_coro_spawn &&
            (gref->name == "print" || gref->name == "println" ||
             gref->name == "eprint" || gref->name == "eprintln");
    } else {
        if (const auto* ft =
                std::get_if<FunctionType>(&mod_.types.get(callee->type).kind)) {
            ret_ty = ft->ret;
            // In a generic instance `()` may stand for a type parameter.
            hc.returns_nothing = !is_coro_spawn &&
                                 ret_ty == mod_.types.void_ty() &&
                                 !cur_fn_->is_monomorphized;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
                const TypeId pty = i < ft->params.size() ? ft->params[i]
                                                         : kInvalidTypeId;
                hc.args.push_back(lower_expr(call.args[i], pty));
            }
        } else {
            for (const ast::Expr* a : call.args)
                hc.args.push_back(lower_expr(a, kInvalidTypeId));
        }
        hc.callee_expr = std::move(callee);
    }

    if (is_coro_spawn)
        ret_ty = mod_.types.intern_task(ret_ty);

    return std::make_unique<HirExpr>(HirExpr{
        .type = ret_ty,
        .span = span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
ModuleAnalyzer::lower_bound_call(TypeId self, std::unique_ptr<HirExpr> recv,
                                 std::string_view method,
                                 const ast::CallExpr& call,
                                 source::SourceSpan span)
{
    const auto bounds = param_bounds_.find(self);
    const std::vector<Bound> declared =
        bounds == param_bounds_.end() ? std::vector<Bound>{}
                                      : bounds->second;
    for (const Bound& bound : declared) {
        if (bound.kind != Bound::Interface)
            continue;
        const std::uint32_t iface_id =
            std::get<InterfaceType>(mod_.types.get(bound.iface).kind)
                .iface_id;
        const auto methods = mod_.interfaces[iface_id].methods;
        const auto found = std::ranges::find_if(
            methods, [method](const auto& m) { return m.name == method; });
        if (found == methods.end())
            continue;
        const auto env = interface_env(bound);
        HirCall hc;
        hc.callee_name = "__slang_bound_method";
        hc.args.push_back(std::move(recv));
        if (call.args.size() != found->params.size()) {
            report_once(Code::S0016,
                        support::format("'{}' expects {} argument(s), got {}",
                                    method, found->params.size(),
                                    call.args.size()),
                        span);
        }
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            const TypeId want =
                i < found->params.size()
                    ? substitute(found->params[i], self, bound.iface, env)
                    : kInvalidTypeId;
            hc.args.push_back(lower_expr(call.args[i], want));
        }
        return std::make_unique<HirExpr>(HirExpr{
            .type = substitute(found->ret, self, bound.iface, env),
            .span = span,
            .kind = std::move(hc),
        });
    }
    report_once(Code::S0030,
                support::format("'{}' has no method '{}'",
                            mod_.types.to_string(self), method),
                span, "only a bound on the type parameter can promise one");
    for (const ast::Expr* a : call.args)
        lower_expr(a, kInvalidTypeId);
    return error_expr(span);
}

} // namespace slang::sema
