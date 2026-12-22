/// @file
/// @brief Calls of functions and methods, with their arguments and defaults.

#include "arguments.hpp"
#include "bounds.hpp"
#include "constants.hpp"
#include "integer_methods.hpp"
#include "intrinsics.hpp"
#include "simd_methods.hpp"
#include "interface_values.hpp"
#include "lengths.hpp"
#include "builtins.hpp"
#include "outside_methods.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "static_calls.hpp"
#include "syntax_queries.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"
#include "slang/support/target_features.hpp"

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
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"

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

/// @brief Tells whether a method is a `.dup()` call that may allocate in a region.
/// @param sig Method signature.
/// @param types Table with the types in it.
/// @return `true` for `.dup()` methods taking `self: *Self` and returning `Self`.
bool is_dup_method(const FnSig& sig, const TypeTable& types)
{
    if (sig.param_types.size() != 1)
        return false;
    const bool named_dup =
        (sig.ast != nullptr && sig.ast->name == "dup") ||
        sig.name.ends_with(".dup$derived") ||
        sig.name.starts_with("__slang_dup$");
    if (!named_dup)
        return false;
    const auto* ptr =
        std::get_if<PointerType>(&types.get(sig.param_types[0]).kind);
    return ptr != nullptr && ptr->pointee == sig.ret_type;
}

} // namespace

std::unique_ptr<HirExpr>
Calls::region_of_construction(const std::string& ctor,
                                       source::SourceSpan span)
{
    a_.ctor_edges_[a_.cur_fn_->name].insert(ctor);
    HirCall region;
    region.callee_name = "__slang_active_region";
    return std::make_unique<HirExpr>(HirExpr{
        .type = a_.mod_.types.raw_ptr_ty(),
        .span = span,
        .kind = std::move(region),
    });
}

std::unique_ptr<HirExpr>
Calls::lower_default(const FnSig& callee, std::size_t index)
{
    const ast::Param& param = callee.ast->params[index];
    const TypeId type = callee.param_types[index];
    if (default_reads_params(*callee.ast, index)) {
        HirCall call;
        call.callee_name = declare_default(callee.name, index);
        const FnSig& computes = a_.fn_sigs_.at(call.callee_name);
        for (std::size_t i = 0; i < index; ++i) {
            call.args.push_back(std::make_unique<HirExpr>(HirExpr{
                .type = computes.param_types[i],
                .span = param.default_value->span,
                .kind = HirArgumentRef{.index = static_cast<std::uint32_t>(i),
                                       .is_lent = computes.lent_params[i]},
            }));
        }
        a_.call_edges_[a_.cur_fn_->name].insert(call.callee_name);
        return std::make_unique<HirExpr>(
            HirExpr{.type = type,
                    .span = param.default_value->span,
                    .kind = std::move(call)});
    }
    const ScopedModulePrefix in_module(a_.cur_module_prefix_,
                                       callee.module_prefix);
    static const std::map<std::string, TypeId> kNoParams;
    const auto env = a_.method_type_envs_.find(callee.name);
    const auto* outer_env = std::exchange(
        a_.cur_type_env_, env != a_.method_type_envs_.end() ? &env->second
                                                      : &kNoParams);
    auto outer_owner = std::exchange(a_.cur_owner_struct_, callee.owner_struct);
    auto outer_scopes = std::exchange(a_.scopes_, {});
    const bool outer_unsafe = std::exchange(
        a_.cur_unsafe_,
        std::ranges::any_of(callee.ast->attrs, [](const auto& attr) {
            return attr.name == "unsafe";
        }));
    auto lowered = a_.lower_expr(param.default_value, type);
    a_.cur_unsafe_ = outer_unsafe;
    a_.scopes_ = std::move(outer_scopes);
    a_.cur_owner_struct_ = std::move(outer_owner);
    a_.cur_type_env_ = outer_env;
    return lowered;
}

bool Calls::returns_held(const FnSig& sig) const
{
    const auto env = a_.method_type_envs_.find(sig.name);
    if (sig.ast == nullptr || env == a_.method_type_envs_.end() ||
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
    if (const auto st = a_.struct_decls_.find(owner); st != a_.struct_decls_.end())
        return std::ranges::all_of(st->second->generics, is_plain);
    const auto en = a_.enum_decls_.find(owner);
    return en == a_.enum_decls_.end() ||
           std::ranges::all_of(en->second->generics, is_plain);
}

std::string Calls::declare_default(const std::string& function,
                                            std::size_t index)
{
    const FnSig& whole = a_.fn_sigs_.at(function); // std::map: stable reference
    const ast::Param& param = whole.ast->params[index];
    std::string name = support::format("{}$default${}", function, param.name);
    if (a_.fn_sigs_.contains(name))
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
        const auto kind = a_.mod_.types.get(type).kind;
        const auto* pointer = std::get_if<PointerType>(&kind);
        const auto* slice = std::get_if<SliceType>(&kind);
        const bool is_copied = pointer != nullptr || slice != nullptr ||
                               std::holds_alternative<StrType>(kind);
        sig.lent_params.push_back(!is_copied);
        sig.param_types.push_back(
            pointer != nullptr
                ? a_.mod_.types.intern_pointer(pointer->pointee, false,
                                            pointer->is_region_fat)
            : slice != nullptr ? a_.mod_.types.intern_slice(slice->elem, false)
            : is_copied        ? type
                               : a_.mod_.types.intern_pointer(type, false));
    }
    if (type_holds_reference(a_.mod_, sig.ret_type) &&
        sig.ret_type != a_.mod_.types.error_ty())
        a_.report_once(Code::S0041,
                    support::format("the default of '{}' is computed from another "
                                    "parameter, so it cannot be a '{}', which "
                                    "may hold a reference to it",
                                    param.name,
                                    a_.mod_.types.to_string(sig.ret_type)),
                    param.default_value->span,
                    "use a type that owns its value, or compute it in the body");

    const auto* result = a_.derived_code_.make<ast::Stmt>(
        ast::Stmt{.span = param.default_value->span,
                  .kind = ast::ReturnStmt{.value = param.default_value}});
    ast::FunDecl decl = *whole.ast;
    decl.name = a_.derived_code_.intern(name);
    decl.is_pub = false;
    decl.generics = {};
    decl.params = whole.ast->params.first(index);
    decl.ret_type = param.type;
    decl.span = param.span;
    decl.body = a_.derived_code_.make<ast::BlockStmt>(ast::BlockStmt{
        .label = {},
        .stmts = a_.derived_code_.alloc_span(std::vector{result}),
        .span = param.default_value->span});
    std::vector<ast::Attribute> attrs;
    std::ranges::copy_if(whole.ast->attrs, std::back_inserter(attrs),
                         [](const auto& a) { return a.name == "unsafe"; });
    decl.attrs = a_.derived_code_.alloc_span(attrs);
    sig.ast = a_.derived_code_.make<ast::FunDecl>(decl);

    const auto env = a_.method_type_envs_.find(function);
    auto types = env != a_.method_type_envs_.end()
                     ? env->second
                     : std::map<std::string, TypeId>{};
    a_.method_type_envs_[name] = types;
    a_.pending_mono_funs_.push_back(PendingMonoFun{
        .canonical_name = name,
        .ast = sig.ast,
        .owner_struct = sig.owner_struct,
        .type_env = std::move(types),
        .requested_at = a_.requested_at_,
    });
    a_.fn_sigs_[name] = std::move(sig);
    return name;
}

std::unique_ptr<HirExpr>
Calls::build_direct_call(std::string target,
                                  std::unique_ptr<HirExpr> recv, CallSite site)
{
    if (!site.is_chosen)
        a_.require_visible_method(a_.fn_sigs_.at(target), site.span);
    if (const auto* decl = a_.fn_sigs_.at(target).ast;
        decl != nullptr && OutsideMethods::has_owner_bounds(*decl) &&
        !OutsideMethods(a_).meets_owner_bounds(target, site.span))
        return a_.error_expr(site.span);
    if (const auto* decl = a_.fn_sigs_.at(target).ast;
        decl != nullptr &&
        !bind_arguments(site, decl->params, recv != nullptr,
                        shown_name(target, decl->name),
                        a_.derived_code_, a_.diag_))
        return a_.error_expr(site.span);
    if (const FnSig& tmpl = a_.fn_sigs_.at(target); tmpl.is_generic) {
        std::vector<TypeId> gargs;
        if (!site.generic_args.empty()) {
            for (const ast::TypeNode* a : site.generic_args) {
                gargs.push_back(
                    Lengths(a_).argument(a, *a_.cur_type_env_, a_.cur_owner_struct_));
            }
        } else if (auto inferred = Generics(a_).infer_generic_args(
                       tmpl.ast->generics, tmpl.ast->params, site,
                       tmpl.ast->name)) {
            gargs = std::move(*inferred);
        } else {
            return a_.error_expr(site.span);
        }
        if (gargs.size() != tmpl.ast->generics.size()) {
            // Reports S0009.
            Generics(a_).instantiate_generic_fun(target, gargs, site.span);
            return a_.error_expr(site.span);
        }
        target = Generics(a_).instantiate_generic_fun(target, gargs, site.span);
        if (target.empty())
            return a_.error_expr(site.span);
    }

    const FnSig& sig = a_.fn_sigs_.at(target); // std::map: stable reference
    if (is_unsafe_to_call(sig.ast))
        (void)a_.require_unsafe(sig.ast->is_extern
                                 ? std::string("calling an 'extern' function")
                                 : support::format("calling '{}', marked '@[unsafe(call)]',",
                                                   sig.ast->name),
                             site.span);
    if (sig.ast != nullptr) {
        // Enforce `@[target_feature("...")]` safety: caller must either have all
        // required features statically or be marked `@[unsafe]`.
        std::string missing_feats;
        for (const ast::Attribute& attr : sig.ast->attrs) {
            if (attr.name != "target_feature")
                continue;
            std::string bad;
            if (auto feats = support::parse_target_feature_list(attr.arg, bad)) {
                for (const std::string& f : *feats) {
                    if (!a_.cur_target_features_.contains(f)) {
                        if (!missing_feats.empty())
                            missing_feats += ", ";
                        missing_feats += f;
                    }
                }
            }
        }
        if (!missing_feats.empty()) {
            (void)a_.require_unsafe(
                support::format(
                    "calling '{}', which requires target feature(s) '{}',",
                    sig.ast->name, missing_feats),
                site.span);
        }
        // Enforce `@[intrinsic("...")]` safety and target-feature gating.
        if (const auto mark = std::ranges::find(
                sig.ast->attrs, "intrinsic", &ast::Attribute::name);
            mark != sig.ast->attrs.end()) {
            const std::string_view iname = mark->arg;
            if (intrinsic_requires_unsafe(iname, a_.cur_module_prefix_)) {
                (void)a_.require_unsafe(
                    support::format("calling intrinsic '{}'", iname), site.span);
            }
            if (const auto req = intrinsic_target_req(iname)) {
                const bool arch_ok = a_.target_info_.arch == req->arch;
                const bool feat_ok =
                    a_.cur_target_features_.contains(std::string(req->feature)) ||
                    (!req->alt_feat.empty() &&
                     a_.cur_target_features_.contains(std::string(req->alt_feat)));
                if (!arch_ok || !feat_ok) {
                    a_.report_once(
                        Code::S0013,
                        support::format(
                            "intrinsic '{}' requires target '{}' with feature '{}'",
                            iname, req->arch, req->feature),
                        site.span,
                        support::format(
                            "mark the function with '@[target_feature(\"{}\")]' "
                            "or guard with 'if target_has(\"{}\")'",
                            req->feature, req->feature));
                }
            }
        }
    }
    HirCall hc;
    hc.callee_name = target;
    hc.is_coro_spawn = site.is_coro_spawn;
    hc.returns_nothing = !site.is_coro_spawn && sig.ast != nullptr &&
                         sig.ast->ret_type == nullptr;
    hc.returns_held = !site.is_coro_spawn && returns_held(sig);
    for (const auto& opt : site.options) {
        if (opt.name == "region") {
            hc.region_override = a_.lower_region_option(opt.value);
        }
    }
    // A constructor or `.dup()` uses the region its call is written in.
    if (hc.region_override == nullptr && !site.is_coro_spawn &&
        ((recv == nullptr && is_constructor(sig, a_.mod_.types)) ||
         (recv != nullptr && is_dup_method(sig, a_.mod_.types)))) {
        hc.region_override = region_of_construction(target, site.span);
    }

    const std::size_t self_count = recv != nullptr ? 1 : 0;
    if (recv != nullptr)
        hc.args.push_back(pass_receiver(std::move(recv), sig));

    const std::size_t formal_count = sig.param_types.size();
    std::optional<std::size_t> imm_idx;
    std::string_view intrinsic_name;
    if (sig.ast != nullptr) {
        if (const auto mark = std::ranges::find(
                sig.ast->attrs, "intrinsic", &ast::Attribute::name);
            mark != sig.ast->attrs.end()) {
            intrinsic_name = mark->arg;
            imm_idx = intrinsic_imm_arg_index(intrinsic_name);
        }
    }
    site.lowered.resize(site.args.size());
    for (std::size_t i = 0; i < site.args.size(); ++i) {
        const std::size_t pi = i + self_count;
        const TypeId pty =
            pi < formal_count ? sig.param_types[pi] : kInvalidTypeId;
        if (site.args[i] == nullptr) {
            hc.args.push_back(lower_default(sig, pi));
            continue;
        }
        if (imm_idx && pi == *imm_idx) {
            const auto cval = Constants(a_).eval_const_expr(site.args[i], pty);
            const auto* num = cval ? std::get_if<BigInt>(&*cval) : nullptr;
            if (num == nullptr) {
                a_.diag_.report(
                    Code::S0003,
                    support::format(
                        "immediate argument of intrinsic '{}' must be a compile-time constant integer",
                        intrinsic_name),
                    site.args[i]->span);
                hc.args.push_back(a_.error_expr(site.args[i]->span));
            } else {
                Constants(a_).validate_int_fits_type(*num, pty,
                                                     site.args[i]->span);
                hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
                    .type = pty,
                    .span = site.args[i]->span,
                    .kind = HirIntLit{.value = *num},
                }));
            }
            continue;
        }
        // Arguments lowered during inference had no expected type yet.
        hc.args.push_back(site.lowered[i] != nullptr
                              ? a_.wrap_implicit_conversion(
                                    std::move(site.lowered[i]), pty)
                              : a_.lower_expr(site.args[i], pty));
    }
    if (hc.args.size() != formal_count) {
        // Only without a declaration; bind_arguments() has counted others.
        a_.diag_.report(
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

    if (!site.is_coro_spawn)
        a_.call_edges_[a_.cur_fn_->name].insert(target);
    return std::make_unique<HirExpr>(HirExpr{
        .type = site.is_coro_spawn ? a_.mod_.types.intern_task(sig.ret_type)
                                   : sig.ret_type,
        .span = site.span,
        .kind = std::move(hc),
    });
}

std::unique_ptr<HirExpr>
Calls::pass_receiver(std::unique_ptr<HirExpr> recv, const FnSig& sig)
{
    if (sig.param_types.empty())
        return recv;
    const TypeId self_ty = sig.param_types[0];
    if (std::holds_alternative<PointerType>(a_.mod_.types.get(recv->type).kind))
        return a_.to_read_only(std::move(recv), self_ty);
    const auto* pt = std::get_if<PointerType>(&a_.mod_.types.get(self_ty).kind);
    if (pt == nullptr)
        return recv;
    const bool is_mut = pt->is_mut;
    const auto span = recv->span;
    if (is_mut)
        OperatorMethods(a_).make_writable(*recv);
    a_.require_address(*recv);
    return std::make_unique<HirExpr>(HirExpr{
        .type = self_ty,
        .span = span,
        .kind = HirAddrOf{.target = std::move(recv), .is_mut = is_mut},
    });
}

std::unique_ptr<HirExpr>
Calls::lower_call_expr(const ast::CallExpr& call, TypeId expected,
                                source::SourceSpan span, bool is_coro_spawn)
{
    if (const ast::CallOption* opt = wrong_option(call.options))
        a_.report_once(Code::S0050,
                    opt->name == "region"
                        ? std::string("the option 'region' is given twice")
                        : support::format("a call has no option '{}'",
                                          opt->name),
                    opt->span, "the only one is 'region', as in "
                               "'f@(region: r)(...)'");
    if (const auto* id = std::get_if<ast::IdentExpr>(&call.callee->kind)) {
        if (auto e = lower_named_call(*id, call, span, is_coro_spawn))
            return e;
        if (auto e = Builtins(a_).lower_builtin_call(*id, call, span))
            return e;
        if (auto e = Builtins(a_).lower_raw_memory_call(*id, call, span))
            return e;
        if (id->name == "drop" && call.args.size() == 1)
            return Builtins(a_).lower_drop_call(call, span);
    }
    if (const auto* fld = std::get_if<ast::FieldExpr>(&call.callee->kind)) {
        if (auto e = lower_field_call(*fld, call, expected, span,
                                      is_coro_spawn))
            return e;
    }
    return lower_value_call(call, span, is_coro_spawn);
}

std::unique_ptr<HirExpr>
Calls::lower_named_call(const ast::IdentExpr& id,
                                 const ast::CallExpr& call,
                                 source::SourceSpan span, bool is_coro_spawn)
{
    const std::string sname(id.name);
    const std::string q_sname = a_.resolve_local_or_qualified(sname);
    CallSite site{.args = call.args,
                  .generic_args = id.generic_args,
                  .options = call.options,
                  .span = span,
                  .is_coro_spawn = is_coro_spawn};
    if (a_.lookup_local(sname) == nullptr) {
        if (names_type(sname, q_sname)) {
            std::string_view path = id.name;
            return lower_type_call({&path, 1}, q_sname, std::move(site));
        }
        if (a_.fn_sigs_.contains(q_sname) &&
                   !a_.resolved_consts_.contains(q_sname)) {
            return build_direct_call(q_sname, nullptr, std::move(site));
        }
    }
    return nullptr;
}

std::optional<std::string>
Calls::infer_owner(const std::string& owner, std::string_view method,
                            CallSite& site)
{
    const auto st = a_.struct_decls_.find(owner);
    const auto en = a_.enum_decls_.find(owner);
    const auto generics = st != a_.struct_decls_.end()   ? st->second->generics
                          : en != a_.enum_decls_.end() ? en->second->generics
                                                    : std::span<ast::GenericParam>{};
    if (generics.empty())
        return owner;
    const auto methods = OutsideMethods(a_).methods_of(
        owner, st != a_.struct_decls_.end() ? st->second->methods
                                         : en->second->methods);
    const auto called = std::ranges::find(methods, method, &ast::FunDecl::name);
    if (called == methods.end() ||
        std::ranges::any_of((*called)->params, &ast::Param::is_self))
        return owner; // Such as a variant, which finds its type itself.
    const std::string what = support::format(
        "{}.{}",
        st != a_.struct_decls_.end() ? st->second->name : en->second->name, method);
    if (!bind_arguments(site, (*called)->params, false, what, a_.derived_code_,
                        a_.diag_))
        return std::nullopt;
    const auto args =
        Generics(a_).infer_generic_args(generics, (*called)->params, site, what);
    if (!args)
        return std::nullopt;
    const TypeId type =
        st != a_.struct_decls_.end()
            ? Generics(a_).instantiate_generic_struct(owner, st->second, *args, site.span)
            : Generics(a_).instantiate_generic_enum(owner, en->second, *args, site.span);
    if (type == a_.mod_.types.error_ty())
        return std::nullopt;
    const auto& kind = a_.mod_.types.get(type).kind;
    const auto* made = std::get_if<StructType>(&kind);
    return made != nullptr ? made->name : std::get<EnumType>(kind).name;
}

std::unique_ptr<HirExpr>
Calls::lower_field_call(const ast::FieldExpr& fld,
                                 const ast::CallExpr& call, TypeId expected,
                                 source::SourceSpan span, bool is_coro_spawn)
{
    CallSite site{.args = call.args,
                  .generic_args = fld.generic_args,
                  .options = call.options,
                  .span = span,
                  .is_coro_spawn = is_coro_spawn};
    if (fld.field == "new" && names_type(fld.target)) {
        a_.diag_.report(Code::S0046,
                     "'new' runs when the type is called, not by its name",
                     span, "write 'Type(...)'");
        return a_.error_expr(span);
    }
    // `T.method(...)` on a type parameter, `i64.from_str(...)`.
    if (auto e = StaticCalls(a_).lower(fld, site))
        return e;
    // `Simd![T, N].splat(...)`, `Simd![T, N].load(...)`, etc.
    if (auto e = SimdMethods(a_).lower_static(fld, call, span))
        return e;
    // Static struct method `Struct.method(...)` / `mod.Struct![T].method(...)`.
    if (auto st_ref = a_.resolve_static_owner(fld.target)) {
        std::string owner = st_ref->first;
        if (st_ref->second.empty()) {
            const auto made = infer_owner(owner, fld.field, site);
            if (!made)
                return a_.error_expr(span);
            owner = *made;
        } else if (const auto en = a_.enum_decls_.find(owner);
            en != a_.enum_decls_.end()) {
            const TypeId ety = Generics(a_).instantiate_generic_enum(
                owner, en->second, st_ref->second, *a_.cur_type_env_,
                a_.cur_owner_struct_, span);
            if (const auto* et =
                    std::get_if<EnumType>(&a_.mod_.types.get(ety).kind))
                owner = et->name;
        } else {
            const TypeId sty = Generics(a_).instantiate_generic_struct(
                owner, a_.struct_decls_.at(owner), st_ref->second,
                *a_.cur_type_env_, a_.cur_owner_struct_, span);
            if (const auto* st =
                    std::get_if<StructType>(&a_.mod_.types.get(sty).kind))
                owner = st->name;
        }
        const std::string target =
            support::format("{}.{}", owner, fld.field);
        if (a_.fn_sigs_.contains(target))
            return build_direct_call(target, nullptr, std::move(site));
    }

    if (auto ety =
            a_.resolve_enum_target_type(fld.target, expected, span)) {
        if (*ety == a_.mod_.types.error_ty())
            return a_.error_expr(span);
        if (auto lit =
                lower_variant_call(*ety, fld.field, call.args, span))
            return lit;
    }
    // `mod.fn(args...)` / `mod.Struct(args...)`
    if (const auto* id = std::get_if<ast::IdentExpr>(&fld.target->kind)) {
        const std::string* imported = a_.lookup_local(id->name) == nullptr
                                          ? a_.find_import(id->name, span)
                                          : nullptr;
        if (imported != nullptr) {
            const std::string qname =
                a_.imported_item(*imported, fld.field, fld.target->span);
            if (a_.struct_decls_.contains(qname) || a_.enum_decls_.contains(qname) ||
                a_.alias_decls_.contains(qname)) {
                std::array<std::string_view, 2> path{id->name, fld.field};
                return lower_type_call(path, qname, std::move(site));
            }
            if (a_.fn_sigs_.contains(qname)) {
                return build_direct_call(qname, nullptr,
                                         std::move(site));
            }
        }
        if (auto e = Builtins(a_).lower_static_builtin_call(*id, fld.field, call, span))
            return e;
    }

    // Receiver method call (`x.norm_sq()`)
    auto recv = a_.lower_name_or_value(fld.target);
    if (auto inner = OperatorMethods(a_).look_inside(recv, fld.field, fld.target->span))
        recv = std::move(inner);
    TypeId recv_ty = recv->type;
    if (const auto* pt =
            std::get_if<PointerType>(&a_.mod_.types.get(recv_ty).kind)) {
        recv_ty = pt->pointee;
    }
    if (auto e = Builtins(a_).lower_builtin_method(recv, recv_ty, fld.field, call, span))
        return e;
    if (auto e = IntegerMethods(a_).lower(recv, recv_ty, fld, call, span))
        return e;
    if (auto e = SimdMethods(a_).lower_method(recv, recv_ty, fld, call, span))
        return e;

    if (InterfaceValues values(a_);
        a_.is_type_param(recv_ty) || values.is_interface(recv_ty))
        return values.call(recv_ty, std::move(recv), fld.field, std::move(site));

    const auto& recv_kind = a_.mod_.types.get(recv_ty).kind;
    std::string owner;
    if (const auto* st = std::get_if<StructType>(&recv_kind))
        owner = st->name;
    else if (const auto* et = std::get_if<EnumType>(&recv_kind))
        owner = et->name;
    if (!owner.empty()) {
        const std::string mname =
            support::format("{}.{}", owner, fld.field);
        if (a_.fn_sigs_.contains(mname)) {
            if (fld.field == "drop") {
                // The owner would run the destructor a second time.
                a_.diag_.report(
                    Code::S0026,
                    "destructors cannot be called as methods", span,
                    "write 'drop(move value)'");
                return a_.error_expr(span);
            }
            return build_direct_call(mname, std::move(recv),
                                     std::move(site));
        }
    }
    if (fld.field == "dup")
        return lower_dup_call(std::move(recv), recv_ty, std::move(site));
    return nullptr;
}

std::string Calls::not_callable(const HirExpr& callee) const
{
    if (callee.type == a_.mod_.types.error_ty() ||
        std::holds_alternative<FunctionType>(a_.mod_.types.get(callee.type).kind))
        return "";
    const auto* name = std::get_if<HirGlobalRef>(&callee.kind);
    if (name == nullptr || name->is_const ||
        callee.type != a_.mod_.types.void_ty())
        return support::format("this value is '{}', not a function, so it cannot "
                               "be called",
                               a_.mod_.types.to_string(callee.type));
    static constexpr std::array<std::string_view, 5> kPrinters{
        "print", "println", "eprint", "eprintln", "dbg"};
    if (std::ranges::find(kPrinters, name->name) != kPrinters.end())
        return "";
    return "this name is not a function, so it cannot be called";
}

std::unique_ptr<HirExpr>
Calls::lower_value_call(const ast::CallExpr& call,
                                 source::SourceSpan span, bool is_coro_spawn)
{
    auto callee = a_.lower_name_or_value(call.callee);
    if (const std::string why = not_callable(*callee); !why.empty()) {
        a_.report_once(Code::S0013, std::string(why), span);
        callee = a_.error_expr(span);
    }
    HirCall hc;
    hc.is_coro_spawn = is_coro_spawn;
    for (const auto& opt : call.options) {
        if (opt.name == "region") {
            hc.region_override = a_.lower_region_option(opt.value);
        }
    }

    TypeId ret_ty = a_.mod_.types.void_ty();
    if (callee->type == a_.mod_.types.error_ty()) {
        for (const ast::Expr* a : call.args)
            a_.lower_expr(a, kInvalidTypeId);
        return a_.error_expr(span);
    }
    if (const auto* gref = std::get_if<HirGlobalRef>(&callee->kind)) {
        hc.callee_name = gref->name;
        if (gref->name == "dbg") {
            if (call.args.size() != 1) {
                a_.diag_.report(
                    Code::S0016, "dbg() expects exactly 1 argument", span);
                return std::make_unique<HirExpr>(HirExpr{
                    .type = a_.mod_.types.error_ty(),
                    .span = span,
                    .kind = std::move(hc),
                });
            }
            auto arg = a_.lower_expr(call.args[0], kInvalidTypeId);
            const TypeId arg_ty = arg->type;
            hc.args.push_back(std::move(arg));
            return std::make_unique<HirExpr>(HirExpr{
                .type = arg_ty,
                .span = span,
                .kind = std::move(hc),
            });
        }
        for (const ast::Expr* a : call.args)
            hc.args.push_back(a_.lower_expr(a, kInvalidTypeId));
        hc.returns_nothing =
            !is_coro_spawn &&
            (gref->name == "print" || gref->name == "println" ||
             gref->name == "eprint" || gref->name == "eprintln");
    } else {
        if (const auto* ft =
                std::get_if<FunctionType>(&a_.mod_.types.get(callee->type).kind)) {
            ret_ty = ft->ret;
            // In a generic instance `()` may stand for a type parameter.
            hc.returns_nothing = !is_coro_spawn &&
                                 ret_ty == a_.mod_.types.void_ty() &&
                                 !a_.cur_fn_->is_monomorphized;
            for (std::size_t i = 0; i < call.args.size(); ++i) {
                const TypeId pty = i < ft->params.size() ? ft->params[i]
                                                         : kInvalidTypeId;
                hc.args.push_back(a_.lower_expr(call.args[i], pty));
            }
        } else {
            for (const ast::Expr* a : call.args)
                hc.args.push_back(a_.lower_expr(a, kInvalidTypeId));
        }
        if (!is_coro_spawn)
            a_.cur_fn_->is_suspending = true;
        hc.callee_expr = std::move(callee);
    }

    if (is_coro_spawn)
        ret_ty = a_.mod_.types.intern_task(ret_ty);

    return std::make_unique<HirExpr>(HirExpr{
        .type = ret_ty,
        .span = span,
        .kind = std::move(hc),
    });
}

std::string Calls::ensure_derived_dup(TypeId type, source::SourceSpan span)
{
    const TypeTable& types = a_.mod_.types;
    const auto& kind = types.get(type).kind;
    std::string name;
    std::string owner;
    std::string module_prefix = a_.cur_module_prefix_;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        owner = a_.mod_.structs[st->struct_id].name;
        name = support::format("{}.dup$derived", owner);
        module_prefix = module_prefix_of(owner);
    } else if (const auto* et = std::get_if<EnumType>(&kind)) {
        owner = a_.mod_.enums[et->enum_id].name;
        name = support::format("{}.dup$derived", owner);
        module_prefix = module_prefix_of(owner);
    } else {
        name = support::format("__slang_dup${}", types.to_string(type));
    }
    if (a_.fn_sigs_.contains(name))
        return name;

    const TypeId ptr_ty = a_.mod_.types.intern_pointer(type, false);
    FnSig sig;
    sig.name = name;
    sig.owner_struct = owner;
    sig.module_prefix = module_prefix;
    sig.param_types = {ptr_ty};
    sig.lent_params = {false};
    sig.ret_type = type;
    a_.fn_sigs_[name] = sig;

    HirFunction fn;
    fn.name = name;
    fn.module = module_prefix;
    fn.is_instance = true;
    fn.ret_type = type;
    fn.span = span;
    fn.params = {0};
    fn.locals.push_back(HirLocal{
        .id = 0,
        .name = "self",
        .type = ptr_ty,
        .is_const = true,
        .is_param = true,
        .span = span,
    });

    HirFunction* outer_fn = a_.cur_fn_;
    a_.cur_fn_ = &fn;

    const auto deref_self = [&]() {
        auto self_ref = std::make_unique<HirExpr>(HirExpr{
            .type = ptr_ty,
            .span = span,
            .kind = HirLocalRef{.local_id = 0, .name = "self", .is_move = false},
        });
        return std::make_unique<HirExpr>(HirExpr{
            .type = type,
            .span = span,
            .kind = HirDeref{.target = std::move(self_ref)},
        });
    };

    const auto dup_place = [&](std::unique_ptr<HirExpr> place, TypeId part_ty)
        -> std::unique_ptr<HirExpr> {
        if (!handle_clone_fn(a_.mod_.types, part_ty).empty()) {
            HirCall hc;
            hc.callee_name = "__slang_clone";
            hc.args.push_back(std::move(place));
            return std::make_unique<HirExpr>(HirExpr{
                .type = part_ty,
                .span = span,
                .kind = std::move(hc),
            });
        }
        if (Bounds(a_).is_copy_type(part_ty))
            return place;
        std::string callee;
        const auto& pk = a_.mod_.types.get(part_ty).kind;
        if (const auto* pst = std::get_if<StructType>(&pk)) {
            const std::string m = support::format(
                "{}.dup", a_.mod_.structs[pst->struct_id].name);
            if (a_.fn_sigs_.contains(m))
                callee = m;
        } else if (const auto* pet = std::get_if<EnumType>(&pk)) {
            const std::string m = support::format(
                "{}.dup", a_.mod_.enums[pet->enum_id].name);
            if (a_.fn_sigs_.contains(m))
                callee = m;
        }
        if (callee.empty())
            callee = ensure_derived_dup(part_ty, span);
        const TypeId part_ptr = a_.mod_.types.intern_pointer(part_ty, false);
        auto addr = std::make_unique<HirExpr>(HirExpr{
            .type = part_ptr,
            .span = span,
            .kind = HirAddrOf{.target = std::move(place), .is_mut = false},
        });
        return build_direct_call(callee, std::move(addr), CallSite{.span = span});
    };

    auto body = std::make_unique<HirBlock>();
    body->span = span;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const auto& hs = a_.mod_.structs[st->struct_id];
        HirStructLit lit{.struct_id = st->struct_id, .fields = {}, .order = {}};
        for (std::uint32_t i = 0; i < hs.fields.size(); ++i) {
            auto fld_expr = std::make_unique<HirExpr>(HirExpr{
                .type = hs.fields[i].type,
                .span = span,
                .kind = HirField{.target = deref_self(),
                                 .field_name = hs.fields[i].name,
                                 .field_index = i,
                                 .auto_deref = false},
            });
            lit.fields.push_back(
                dup_place(std::move(fld_expr), hs.fields[i].type));
        }
        auto val = std::make_unique<HirExpr>(HirExpr{
            .type = type,
            .span = span,
            .kind = std::move(lit),
        });
        body->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirReturn{.value = std::move(val)},
        }));
    } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
        HirTupleLit lit;
        for (std::uint32_t i = 0; i < tt->elems.size(); ++i) {
            auto fld_expr = std::make_unique<HirExpr>(HirExpr{
                .type = tt->elems[i],
                .span = span,
                .kind = HirField{.target = deref_self(),
                                 .field_name = std::to_string(i),
                                 .field_index = i,
                                 .auto_deref = false},
            });
            lit.elements.push_back(
                dup_place(std::move(fld_expr), tt->elems[i]));
        }
        auto val = std::make_unique<HirExpr>(HirExpr{
            .type = type,
            .span = span,
            .kind = std::move(lit),
        });
        body->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirReturn{.value = std::move(val)},
        }));
    } else if (const auto* at = std::get_if<ArrayType>(&kind)) {
        HirArrayLit lit;
        for (std::uint64_t i = 0; i < at->length; ++i) {
            auto idx = std::make_unique<HirExpr>(HirExpr{
                .type = a_.mod_.types.usize_ty(),
                .span = span,
                .kind = HirIntLit{.value = bigint::BigInt(i)},
            });
            auto elem_expr = std::make_unique<HirExpr>(HirExpr{
                .type = at->elem,
                .span = span,
                .kind = HirIndex{.target = deref_self(),
                                 .index = std::move(idx)},
            });
            lit.elements.push_back(dup_place(std::move(elem_expr), at->elem));
        }
        auto val = std::make_unique<HirExpr>(HirExpr{
            .type = type,
            .span = span,
            .kind = std::move(lit),
        });
        body->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirReturn{.value = std::move(val)},
        }));
    } else if (const auto* et = std::get_if<EnumType>(&kind)) {
        const auto& he = a_.mod_.enums[et->enum_id];
        HirMatch hm;
        hm.scrutinee = deref_self();
        for (std::size_t v_idx = 0; v_idx < he.variants.size(); ++v_idx) {
            const auto& var = he.variants[v_idx];
            HirMatchArm arm;
            arm.pattern_span = span;
            arm.tag_value = static_cast<std::int64_t>(var.tag);
            HirEnumLit elit{.enum_id = et->enum_id,
                            .variant_index = static_cast<std::uint32_t>(v_idx),
                            .payload = {}};
            for (std::size_t p_idx = 0; p_idx < var.payload.size(); ++p_idx) {
                const TypeId p_ty = var.payload[p_idx];
                const auto lid = static_cast<LocalId>(fn.locals.size());
                fn.locals.push_back(HirLocal{
                    .id = lid,
                    .name = support::format("$p{}", p_idx),
                    .type = p_ty,
                    .is_const = true,
                    .span = span,
                });
                arm.bound_locals.push_back(lid);
                arm.bound_payload_indices.push_back(
                    static_cast<std::uint32_t>(p_idx));
                auto pref = std::make_unique<HirExpr>(HirExpr{
                    .type = p_ty,
                    .span = span,
                    .kind = HirLocalRef{.local_id = lid,
                                        .name = support::format("$p{}", p_idx),
                                        .is_move = false},
                });
                elit.payload.push_back(dup_place(std::move(pref), p_ty));
            }
            auto rval = std::make_unique<HirExpr>(HirExpr{
                .type = type,
                .span = span,
                .kind = std::move(elit),
            });
            arm.body = std::make_unique<HirBlock>();
            arm.body->span = span;
            arm.body->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
                .span = span,
                .kind = HirReturn{.value = std::move(rval)},
            }));
            hm.arms.push_back(std::move(arm));
        }
        auto match_expr = std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hm),
        });
        body->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirExprStmt{.expr = std::move(match_expr)},
        }));
    } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
        HirMatch hm;
        hm.scrutinee = deref_self();
        for (std::size_t m_idx = 0; m_idx < ut->members.size(); ++m_idx) {
            const TypeId m_ty = ut->members[m_idx];
            HirMatchArm arm;
            arm.pattern_span = span;
            arm.is_type_match = true;
            arm.match_type = m_ty;
            arm.tag_value = static_cast<std::int64_t>(m_idx);
            const auto lid = static_cast<LocalId>(fn.locals.size());
            fn.locals.push_back(HirLocal{
                .id = lid,
                .name = "$u",
                .type = m_ty,
                .is_const = true,
                .span = span,
            });
            arm.bound_locals.push_back(lid);
            auto mref = std::make_unique<HirExpr>(HirExpr{
                .type = m_ty,
                .span = span,
                .kind = HirLocalRef{.local_id = lid, .name = "$u", .is_move = false},
            });
            auto dupped = dup_place(std::move(mref), m_ty);
            auto casted = a_.wrap_implicit_conversion(std::move(dupped), type);
            arm.body = std::make_unique<HirBlock>();
            arm.body->span = span;
            arm.body->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
                .span = span,
                .kind = HirReturn{.value = std::move(casted)},
            }));
            hm.arms.push_back(std::move(arm));
        }
        auto match_expr = std::make_unique<HirExpr>(HirExpr{
            .type = a_.mod_.types.void_ty(),
            .span = span,
            .kind = std::move(hm),
        });
        body->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
            .span = span,
            .kind = HirExprStmt{.expr = std::move(match_expr)},
        }));
    }

    fn.body = std::move(body);
    a_.cur_fn_ = outer_fn;
    a_.mod_.functions.push_back(std::move(fn));
    return name;
}

std::unique_ptr<HirExpr>
Calls::lower_dup_call(std::unique_ptr<HirExpr> recv, TypeId recv_ty,
                      CallSite site)
{
    if (!site.args.empty()) {
        a_.report_once(
            Code::S0016,
            support::format("'dup' expects 0 argument(s), got {}",
                            site.args.size()),
            site.span);
        for (const ast::Expr* arg : site.args)
            a_.lower_expr(arg, kInvalidTypeId);
        return a_.error_expr(site.span);
    }
    if (!site.generic_args.empty()) {
        a_.report_once(Code::S0009, "'dup' takes no generic arguments",
                       site.span);
        return a_.error_expr(site.span);
    }

    const TypeTable& types = a_.mod_.types;
    if (recv_ty == types.error_ty())
        return a_.error_expr(site.span);

    if (const auto it = a_.interface_name_to_type_.find("std.core.Dup");
        it != a_.interface_name_to_type_.end()) {
        const Bound dup_bound{.kind = Bound::Interface, .iface = it->second};
        const auto problems = Bounds(a_).dup_problems(recv_ty, dup_bound);
        if (!problems.empty()) {
            std::string detail;
            for (const std::string& p : problems)
                detail += (detail.empty() ? "" : "; ") + p;
            a_.report_once(
                Code::S0030,
                support::format("'{}' has no method 'dup'",
                                types.to_string(recv_ty)),
                site.span, std::move(detail));
            return a_.error_expr(site.span);
        }
    }

    if (!handle_clone_fn(types, recv_ty).empty()) {
        if (std::holds_alternative<PointerType>(types.get(recv->type).kind))
            recv = a_.deref(std::move(recv));
        HirCall hc;
        hc.callee_name = "__slang_clone";
        hc.args.push_back(std::move(recv));
        return std::make_unique<HirExpr>(HirExpr{
            .type = recv_ty,
            .span = site.span,
            .kind = std::move(hc),
        });
    }

    if (Bounds(a_).is_copy_type(recv_ty)) {
        if (std::holds_alternative<PointerType>(types.get(recv->type).kind))
            return a_.deref(std::move(recv));
        return recv;
    }

    const std::string derived = ensure_derived_dup(recv_ty, site.span);
    return build_direct_call(derived, std::move(recv), std::move(site));
}

} // namespace slang::sema
