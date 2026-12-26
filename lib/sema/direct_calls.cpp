/// @file
/// @brief Calls whose function is known: receiver, arguments, and what the result may refer to.

#include "arguments.hpp"
#include "bounds.hpp"
#include "builtins.hpp"
#include "calls.hpp"
#include "constants.hpp"
#include "extern_signatures.hpp"
#include "generics.hpp"
#include "intrinsics.hpp"
#include "lengths.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "outside_methods.hpp"
#include "syntax_queries.hpp"
#include "zero_needs.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"
#include "slang/support/format.hpp"
#include "slang/support/target_features.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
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

/// @brief Returns how a program calls a function: a constructor by its type.
/// @param target Canonical name, such as `std.collections.Vec.new`.
/// @param name Its own name.
/// @return Part of @p target, or @p name.
std::string_view shown_name(std::string_view target, std::string_view name) {
  if (name != "new" && target != "std.core.String.of")
    return name;
  target.remove_suffix(name.size() + 1);
  // An instance is named after its type arguments too.
  target = target.substr(0, target.find(kInstanceMark));
  return target.substr(target.rfind('.') + 1);
}

/// @brief Tells whether a function makes a value of the type that it belongs to.
/// @param sig Its signature.
/// @param types Table with the types in it.
/// @return `true` for `new`, and for any other function without `self` that returns `Self`, such as
///         `Vec.from`.
bool is_constructor(const FnSig& sig, const TypeTable& types) {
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
bool is_dup_method(const FnSig& sig, const TypeTable& types) {
  if (sig.param_types.size() != 1)
    return false;
  const bool named_dup = (sig.ast != nullptr && sig.ast->name == "dup") ||
                         sig.name.ends_with(".dup$derived") || sig.name.starts_with("__slang_dup$");
  if (!named_dup)
    return false;
  const auto* ptr = std::get_if<PointerType>(&types.get(sig.param_types[0]).kind);
  return ptr != nullptr && ptr->pointee == sig.ret_type;
}

} // namespace

std::unique_ptr<HirExpr> Calls::region_of_construction(const std::string& ctor,
                                                       source::SourceSpan span) {
  a_.ctor_edges_[a_.cur_fn_->name].insert(ctor);
  HirCall region;
  region.callee_name = "$slang_active_region";
  return std::make_unique<HirExpr>(HirExpr{
      .type = a_.mod_.types.raw_ptr_ty(),
      .span = span,
      .kind = std::move(region),
  });
}

bool Calls::returns_held(const FnSig& sig) const {
  const auto env = a_.method_type_envs_.find(sig.name);
  if (sig.ast == nullptr || env == a_.method_type_envs_.end() || env->second.empty() ||
      !is_made_of_params(sig.ast->ret_type, env->second))
    return false;
  // A method of an interface could return a view into what it is called on.
  const auto is_plain = [](const ast::GenericParam& param) {
    return std::ranges::all_of(param.bounds, [](const ast::TypeNode* b) {
      const auto* named = std::get_if<ast::NamedType>(&b->kind);
      return named != nullptr && named->path.size() == 1 &&
             (named->path[0] == "usize" || builtin_bound(named->path[0]).has_value());
    });
  };
  if (!std::ranges::all_of(sig.ast->generics, is_plain))
    return false;
  const std::string owner = sig.owner_struct.substr(0, sig.owner_struct.find(kInstanceMark));
  if (const auto st = a_.struct_decls_.find(owner); st != a_.struct_decls_.end())
    return std::ranges::all_of(st->second->generics, is_plain);
  const auto en = a_.enum_decls_.find(owner);
  return en == a_.enum_decls_.end() || std::ranges::all_of(en->second->generics, is_plain);
}

std::unique_ptr<HirExpr> Calls::build_direct_call(std::string target, std::unique_ptr<HirExpr> recv,
                                                  CallSite site) {
  if (!site.is_chosen)
    a_.require_visible_method(a_.fn_sigs_.at(target), site.span);
  if (const auto* decl = a_.fn_sigs_.at(target).ast;
      decl != nullptr && OutsideMethods(a_).is_bounded(*decl) &&
      !OutsideMethods(a_).meets_owner_bounds(target, site.span))
    return a_.error_expr(site.span);
  if (const auto* decl = a_.fn_sigs_.at(target).ast;
      decl != nullptr &&
      !bind_arguments(site, decl->params, recv != nullptr, shown_name(target, decl->name),
                      a_.derived_code_, a_.diag_, decl->is_variadic))
    return a_.error_expr(site.span);
  if (const FnSig& sig = a_.fn_sigs_.at(target); !sig.is_generic && !site.generic_args.empty() &&
                                                 sig.owner_struct.empty() &&
                                                 sig.ast->generics.empty()) {
    a_.report_once(Code::S0009, support::format("'{}' takes no type arguments", sig.ast->name),
                   site.span);
    return a_.error_expr(site.span);
  }
  if (const FnSig& tmpl = a_.fn_sigs_.at(target); tmpl.is_generic) {
    std::vector<TypeId> gargs;
    if (!site.generic_args.empty()) {
      for (const ast::TypeNode* a : site.generic_args) {
        gargs.push_back(Lengths(a_).argument(a, *a_.cur_type_env_, a_.cur_owner_struct_));
      }
    } else if (auto inferred = Generics(a_).infer_generic_args(tmpl.ast->generics, tmpl.ast->params,
                                                               site, tmpl.ast->name)) {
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
    (void)a_.require_unsafe(
        sig.ast->is_extern
            ? std::string("calling an 'extern' function")
            : support::format("calling '{}', marked '@[unsafe(call)]',", sig.ast->name),
        site.span);
  if (sig.ast != nullptr) {
    if (const auto args = a_.method_type_envs_.find(target);
        sig.ast->generics.empty() && args != a_.method_type_envs_.end())
      ZeroNeedCheck(a_).note_use(ZeroUser{.function = sig.ast}, args->second, site.span);
    // Enforce `@[target_feature("...")]` safety: caller must either have all required features
    // statically or be marked `@[unsafe]`.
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
          support::format("calling '{}', which requires target feature(s) '{}',", sig.ast->name,
                          missing_feats),
          site.span);
    }
    // Enforce `@[intrinsic("...")]` safety and target-feature gating.
    if (const auto mark = std::ranges::find(sig.ast->attrs, "intrinsic", &ast::Attribute::name);
        mark != sig.ast->attrs.end()) {
      const std::string_view iname = mark->arg;
      if (intrinsic_requires_unsafe(iname, a_.cur_module_prefix_)) {
        (void)a_.require_unsafe(support::format("calling intrinsic '{}'", iname), site.span);
      }
      if (const auto req = intrinsic_target_req(iname)) {
        const bool arch_ok = a_.target_info_.arch == req->arch;
        const bool feat_ok = a_.cur_target_features_.contains(std::string(req->feature)) ||
                             (!req->alt_feat.empty() &&
                              a_.cur_target_features_.contains(std::string(req->alt_feat)));
        if (!arch_ok || !feat_ok) {
          a_.report_once(Code::S0013,
                         support::format("intrinsic '{}' requires target '{}' with feature '{}'",
                                         iname, req->arch, req->feature),
                         site.span,
                         support::format("mark the function with '@[target_feature(\"{}\")]' "
                                         "or guard with 'if target_has(\"{}\")'",
                                         req->feature, req->feature));
        }
      }
    }
  }
  HirCall hc;
  hc.callee_name = target;
  hc.is_coro_spawn = site.is_coro_spawn;
  hc.returns_nothing = !site.is_coro_spawn && sig.ast != nullptr && sig.ast->ret_type == nullptr;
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
  const bool is_variadic = sig.ast != nullptr && sig.ast->is_variadic;
  std::optional<std::size_t> imm_idx;
  std::string_view intrinsic_name;
  if (sig.ast != nullptr) {
    if (const auto mark = std::ranges::find(sig.ast->attrs, "intrinsic", &ast::Attribute::name);
        mark != sig.ast->attrs.end()) {
      intrinsic_name = mark->arg;
      imm_idx = intrinsic_imm_arg_index(intrinsic_name);
    }
  }
  const auto has_spread_at = [](const ast::Expr* arg) {
    return arg != nullptr && std::holds_alternative<ast::SpreadExpr>(arg->kind);
  };
  std::optional<std::size_t> last_extern_spread;
  if (is_variadic) {
    for (std::size_t i = 0; i < site.args.size(); ++i) {
      if (has_spread_at(site.args[i]))
        last_extern_spread = i;
    }
  }
  std::unique_ptr<HirBlock> spread_blk;
  if (last_extern_spread.has_value()) {
    spread_blk = std::make_unique<HirBlock>();
    spread_blk->span = site.span;
  }
  const auto bind_temp = [&](std::unique_ptr<HirExpr> init,
                             source::SourceSpan sp) -> std::pair<LocalId, TypeId> {
    const TypeId ty = init->type;
    if (ty == a_.mod_.types.void_ty() || ty == a_.mod_.types.error_ty()) {
      spread_blk->stmts.push_back(std::make_unique<HirStmt>(
          HirStmt{.span = sp, .kind = HirExprStmt{.expr = std::move(init)}}));
      return {static_cast<LocalId>(-1), ty};
    }
    const std::string lname = support::format("__spread_{}", a_.cur_fn_->locals.size());
    const LocalId lid =
        a_.declare_local(lname, ty, true, false, sp, std::nullopt, std::nullopt, std::nullopt);
    a_.cur_fn_->locals[lid].needs_drop = type_needs_drop(a_.mod_, ty);
    a_.local_states_[lid].used = true;
    spread_blk->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
        .span = sp,
        .kind = HirLocalInit{.local_id = lid, .init = std::move(init)},
    }));
    return {lid, ty};
  };
  const auto ref_temp = [&](LocalId lid, TypeId ty, source::SourceSpan sp) {
    return std::make_unique<HirExpr>(HirExpr{
        .type = ty,
        .span = sp,
        .kind = HirLocalRef{.local_id = lid, .name = a_.cur_fn_->locals[lid].name},
    });
  };

  site.lowered.resize(site.args.size());
  for (std::size_t i = 0; i < site.args.size(); ++i) {
    const std::size_t pi = i + self_count;
    const TypeId pty = pi < formal_count ? sig.param_types[pi] : kInvalidTypeId;
    if (site.args[i] == nullptr) {
      hc.args.push_back(lower_default(sig, pi, site.span));
      continue;
    }
    if (imm_idx && pi == *imm_idx) {
      const auto cval = Constants(a_).eval_const_expr(site.args[i], pty);
      const auto* num = cval ? std::get_if<BigInt>(&*cval) : nullptr;
      if (num == nullptr) {
        a_.diag_.report(Code::S0003,
                        support::format("immediate argument of intrinsic '{}' must be a "
                                        "compile-time constant integer",
                                        intrinsic_name),
                        site.args[i]->span);
        hc.args.push_back(a_.error_expr(site.args[i]->span));
      } else {
        Constants(a_).validate_int_fits_type(*num, pty, site.args[i]->span);
        hc.args.push_back(std::make_unique<HirExpr>(HirExpr{
            .type = pty,
            .span = site.args[i]->span,
            .kind = HirIntLit{.value = *num},
        }));
      }
      continue;
    }
    if (sig.ast != nullptr && pi < sig.ast->params.size() && sig.ast->params[pi].is_variadic) {
      hc.args.push_back(lower_variadic_arg(site.args[i], std::move(site.lowered[i]), pty));
      continue;
    }
    if (is_variadic && pi >= formal_count) {
      if (const auto* spread = std::get_if<ast::SpreadExpr>(&site.args[i]->kind)) {
        auto val = a_.lower_expr(spread->value, kInvalidTypeId);
        const source::SourceSpan sp = site.args[i]->span;
        const TypeId vty = val->type;
        if (vty == a_.mod_.types.error_ty()) {
          continue;
        }
        if (vty == a_.mod_.types.void_ty()) {
          (void)bind_temp(std::move(val), sp);
          continue;
        }
        const auto vkind = a_.mod_.types.get(vty).kind;
        if (const auto* tt = std::get_if<TupleType>(&vkind)) {
          const auto [lid, ty] = bind_temp(std::move(val), sp);
          for (std::size_t k = 0; k < tt->elems.size(); ++k) {
            auto elem = std::make_unique<HirExpr>(HirExpr{
                .type = tt->elems[k],
                .span = sp,
                .kind =
                    HirField{
                        .target = ref_temp(lid, ty, sp),
                        .field_name = std::to_string(k),
                        .field_index = static_cast<std::uint32_t>(k),
                        .auto_deref = false,
                    },
            });
            hc.args.push_back(as_variadic_argument(a_, std::move(elem)));
          }
          continue;
        }
        if (const auto* ar = std::get_if<ArrayType>(&vkind)) {
          const TypeId elem_ty = ar->elem;
          const std::size_t len = ar->length;
          const auto [lid, ty] = bind_temp(std::move(val), sp);
          for (std::size_t k = 0; k < len; ++k) {
            auto idx = std::make_unique<HirExpr>(HirExpr{
                .type = a_.mod_.types.usize_ty(),
                .span = sp,
                .kind = HirIntLit{.value = BigInt(static_cast<std::uint64_t>(k))},
            });
            auto elem = std::make_unique<HirExpr>(HirExpr{
                .type = elem_ty,
                .span = sp,
                .kind = HirIndex{.target = ref_temp(lid, ty, sp), .index = std::move(idx)},
            });
            hc.args.push_back(as_variadic_argument(a_, std::move(elem)));
          }
          continue;
        }
        if (std::holds_alternative<SliceType>(vkind)) {
          a_.report_once(
              Code::S0067,
              support::format("cannot unpack runtime slice '{}' into 'extern \"C\"' '...'",
                              a_.mod_.types.to_string(vty)),
              sp,
              "only tuples and fixed-size arrays have a compile-time length that can be unpacked "
              "into C varargs");
        } else {
          a_.report_once(Code::S0067,
                         support::format("cannot unpack '{}' into 'extern \"C\"' '...'",
                                         a_.mod_.types.to_string(vty)),
                         sp, "pass a tuple '(a, b)' or a fixed-size array '[N]T'");
        }
        continue;
      }
    }
    // Arguments lowered during inference had no expected type yet.
    auto lowered = site.lowered[i] != nullptr
                       ? a_.wrap_implicit_conversion(std::move(site.lowered[i]), pty)
                       : a_.lower_expr(site.args[i], pty);
    if (is_variadic && pi >= formal_count)
      lowered = as_variadic_argument(a_, std::move(lowered));
    if (last_extern_spread.has_value() && i < *last_extern_spread) {
      const source::SourceSpan sp = lowered->span;
      const auto [lid, ty] = bind_temp(std::move(lowered), sp);
      hc.args.push_back(ty == a_.mod_.types.error_ty() || ty == a_.mod_.types.void_ty()
                            ? a_.error_expr(sp)
                            : ref_temp(lid, ty, sp));
    } else {
      hc.args.push_back(std::move(lowered));
    }
  }
  if (hc.args.size() != formal_count && !is_variadic) {
    // Only without a declaration; bind_arguments() has counted others.
    a_.diag_.report(Code::S0016,
                    support::format("'{}' expects {} argument(s), got {}", target,
                                    formal_count - std::min(self_count, formal_count),
                                    site.args.size()),
                    site.span);
  }
  if (site.is_bound && !last_extern_spread.has_value()) {
    if (self_count == 1)
      hc.order.push_back(0);
    for (const std::uint32_t i : site.order)
      hc.order.push_back(i + static_cast<std::uint32_t>(self_count));
    // Defaults come last.
    for (std::size_t i = 0; i < site.args.size(); ++i) {
      if (site.args[i] == nullptr)
        hc.order.push_back(static_cast<std::uint32_t>(i + self_count));
    }
    if (std::ranges::is_sorted(hc.order))
      hc.order.clear();
  }

  if (!site.is_coro_spawn)
    a_.call_edges_[a_.cur_fn_->name].insert(target);
  const TypeId result_ty =
      site.is_coro_spawn ? a_.mod_.types.intern_task(sig.ret_type) : sig.ret_type;
  auto call_expr = std::make_unique<HirExpr>(HirExpr{
      .type = result_ty,
      .span = site.span,
      .kind = std::move(hc),
  });
  if (spread_blk != nullptr && !spread_blk->stmts.empty()) {
    if (result_ty != a_.mod_.types.void_ty() && result_ty != a_.mod_.types.never_ty()) {
      spread_blk->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
          .span = site.span,
          .kind = HirYield{.label = {}, .value = std::move(call_expr)},
      }));
    } else {
      spread_blk->stmts.push_back(std::make_unique<HirStmt>(HirStmt{
          .span = site.span,
          .kind = HirExprStmt{.expr = std::move(call_expr)},
      }));
    }
    return std::make_unique<HirExpr>(HirExpr{
        .type = result_ty,
        .span = site.span,
        .kind = HirBlockExpr{.label = {}, .body = std::move(spread_blk)},
    });
  }
  return call_expr;
}

std::unique_ptr<HirExpr>
Calls::lower_variadic_arg(const ast::Expr* arg, std::unique_ptr<HirExpr> lowered, TypeId slice_ty) {
  auto& types = a_.mod_.types;
  if (slice_ty == types.error_ty()) {
    if (lowered != nullptr)
      return lowered;
    if (const auto* spread = std::get_if<ast::SpreadExpr>(&arg->kind))
      (void)a_.lower_expr(spread->value, kInvalidTypeId);
    else
      (void)a_.lower_expr(arg, kInvalidTypeId);
    return a_.error_expr(arg->span);
  }
  const TypeId elem_ty = std::get<SliceType>(types.get(slice_ty).kind).elem;
  if (const auto* spread = std::get_if<ast::SpreadExpr>(&arg->kind)) {
    auto val = lowered != nullptr ? std::move(lowered) : a_.lower_expr(spread->value, slice_ty);
    if (val->type == types.error_ty())
      return val;
    if (val->type == types.never_ty())
      return a_.wrap_implicit_conversion(std::move(val), slice_ty);
    if (val->type == slice_ty)
      return val;
    const auto& vkind = types.get(val->type).kind;
    if (const auto* sl = std::get_if<SliceType>(&vkind)) {
      if (sl->elem == elem_ty) {
        return std::make_unique<HirExpr>(HirExpr{
            .type = slice_ty,
            .span = arg->span,
            .kind = HirSlice{.target = std::move(val), .start = nullptr, .end = nullptr},
        });
      }
      a_.report_once(Code::S0010,
                     support::format("spread argument has elements of type '{}', expected '{}'",
                                     types.to_string(sl->elem), types.to_string(elem_ty)),
                     arg->span);
      return a_.error_expr(arg->span);
    }
    if (const auto* ar = std::get_if<ArrayType>(&vkind)) {
      if (ar->elem == elem_ty) {
        return std::make_unique<HirExpr>(HirExpr{
            .type = slice_ty,
            .span = arg->span,
            .kind = HirSlice{.target = std::move(val), .start = nullptr, .end = nullptr},
        });
      }
      a_.report_once(Code::S0010,
                     support::format("spread argument has elements of type '{}', expected '{}'",
                                     types.to_string(ar->elem), types.to_string(elem_ty)),
                     arg->span);
      return a_.error_expr(arg->span);
    }
    if (OperatorMethods(a_).gives_slice(val->type, slice_ty)) {
      a_.report_once(Code::S0010,
                     support::format("cannot spread '{}' directly into '...: {}'",
                                     types.to_string(val->type), types.to_string(elem_ty)),
                     arg->span, "slice it first: '...v[..]'");
      return a_.error_expr(arg->span);
    }
    a_.report_once(
        Code::S0010,
        support::format("cannot spread a value of type '{}'", types.to_string(val->type)),
        arg->span, "only a slice ('[]T', '[]mut T') or fixed array ('[N]T') can be spread");
    return a_.error_expr(arg->span);
  }

  auto val = lowered != nullptr ? a_.wrap_implicit_conversion(std::move(lowered), slice_ty)
                                : a_.lower_expr(arg, slice_ty);
  HirArrayLit* arr_lit = nullptr;
  if (auto* sl = std::get_if<HirSlice>(&val->kind); sl != nullptr && sl->target != nullptr)
    arr_lit = std::get_if<HirArrayLit>(&sl->target->kind);
  else
    arr_lit = std::get_if<HirArrayLit>(&val->kind);
  if (arr_lit != nullptr) {
    bool reported_unspread = false;
    for (auto& el : arr_lit->elements) {
      if (el == nullptr || el->type == types.error_ty() || a_.is_type_compatible(el->type, elem_ty))
        continue;
      const auto& ekind = types.get(el->type).kind;
      TypeId inner_elem = kInvalidTypeId;
      if (const auto* sl = std::get_if<SliceType>(&ekind))
        inner_elem = sl->elem;
      else if (const auto* ar = std::get_if<ArrayType>(&ekind))
        inner_elem = ar->elem;
      if (inner_elem == elem_ty) {
        a_.report_once(Code::S0010,
                       support::format("cannot pass '{}' where '{}' is expected",
                                       types.to_string(el->type), types.to_string(elem_ty)),
                       el->span,
                       "to pass its elements to a '...' parameter, spread it with '...xs'");
        el = a_.error_expr(el->span);
        reported_unspread = true;
      }
    }
    if (reported_unspread && val->type != slice_ty)
      return a_.error_expr(arg->span);
  }
  return val;
}

std::unique_ptr<HirExpr> Calls::pass_receiver(std::unique_ptr<HirExpr> recv, const FnSig& sig) {
  if (sig.param_types.empty())
    return recv;
  const TypeId self_ty = sig.param_types[0];
  if (std::holds_alternative<PointerType>(a_.mod_.types.get(recv->type).kind)) {
    const auto* wanted = std::get_if<PointerType>(&a_.mod_.types.get(self_ty).kind);
    if (wanted == nullptr || wanted->is_mut)
      OperatorMethods(a_).take_mut(*recv);
    return a_.to_read_only(std::move(recv), self_ty);
  }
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

} // namespace slang::sema
