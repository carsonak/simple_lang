/// @file
/// @brief Finds out what a call calls: a function, a method, a constructor, or a value.

#include "calls.hpp"

#include "arguments.hpp"
#include "bounds.hpp"
#include "builtins.hpp"
#include "constants.hpp"
#include "generics.hpp"
#include "integer_methods.hpp"
#include "interface_values.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "outside_methods.hpp"
#include "simd_methods.hpp"
#include "static_calls.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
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

/// @brief Finds the first option of a call, in `f@(name: value)(...)`, that calls do not have or
///        that is written twice.
/// @param options Options in the order written.
/// @return The option, or null when all are right.
const ast::CallOption* wrong_option(std::span<const ast::CallOption> options) {
  for (std::size_t i = 0; i < options.size(); ++i) {
    if (options[i].name != "region" || i > 0)
      return &options[i];
  }
  return nullptr;
}

} // namespace

std::unique_ptr<HirExpr> Calls::lower_call_expr(const ast::CallExpr& call, TypeId expected,
                                                source::SourceSpan span, bool is_coro_spawn) {
  if (const ast::CallOption* opt = wrong_option(call.options))
    a_.report_once(Code::S0050,
                   opt->name == "region" ? std::string("the option 'region' is given twice")
                                         : support::format("a call has no option '{}'", opt->name),
                   opt->span,
                   "the only one is 'region', as in "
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
    if (auto e = lower_field_call(*fld, call, expected, span, is_coro_spawn))
      return e;
  }
  return lower_value_call(call, span, is_coro_spawn);
}

std::unique_ptr<HirExpr> Calls::lower_named_call(const ast::IdentExpr& id,
                                                 const ast::CallExpr& call, source::SourceSpan span,
                                                 bool is_coro_spawn) {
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
    if (a_.fn_sigs_.contains(q_sname) && !a_.resolved_consts_.contains(q_sname)) {
      return build_direct_call(q_sname, nullptr, std::move(site));
    }
  }
  return nullptr;
}

std::optional<std::string> Calls::infer_owner(const std::string& owner, std::string_view method,
                                              CallSite& site) {
  const auto st = a_.struct_decls_.find(owner);
  const auto en = a_.enum_decls_.find(owner);
  const auto generics = st != a_.struct_decls_.end() ? st->second->generics
                        : en != a_.enum_decls_.end() ? en->second->generics
                                                     : std::span<ast::GenericParam>{};
  if (generics.empty())
    return owner;
  const auto methods = OutsideMethods(a_).methods_of(
      owner, st != a_.struct_decls_.end() ? st->second->methods : en->second->methods);
  const auto called = std::ranges::find(methods, method, &ast::FunDecl::name);
  if (called == methods.end() || std::ranges::any_of((*called)->params, &ast::Param::is_self))
    return owner; // Such as a variant, which finds its type itself.
  const std::string what = support::format(
      "{}.{}", st != a_.struct_decls_.end() ? st->second->name : en->second->name, method);
  if (!bind_arguments(site, (*called)->params, false, what, a_.derived_code_, a_.diag_))
    return std::nullopt;
  const auto args = Generics(a_).infer_generic_args(generics, (*called)->params, site, what);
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

std::unique_ptr<HirExpr> Calls::lower_field_call(const ast::FieldExpr& fld,
                                                 const ast::CallExpr& call, TypeId expected,
                                                 source::SourceSpan span, bool is_coro_spawn) {
  CallSite site{.args = call.args,
                .generic_args = fld.generic_args,
                .options = call.options,
                .span = span,
                .is_coro_spawn = is_coro_spawn};
  if (fld.field == "new" && names_type(fld.target)) {
    a_.diag_.report(Code::S0046, "'new' runs when the type is called, not by its name", span,
                    "write 'Type(...)'");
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
    } else if (const auto en = a_.enum_decls_.find(owner); en != a_.enum_decls_.end()) {
      const TypeId ety = Generics(a_).instantiate_generic_enum(
          owner, en->second, st_ref->second, *a_.cur_type_env_, a_.cur_owner_struct_, span);
      if (const auto* et = std::get_if<EnumType>(&a_.mod_.types.get(ety).kind))
        owner = et->name;
    } else {
      const TypeId sty =
          Generics(a_).instantiate_generic_struct(owner, a_.struct_decls_.at(owner), st_ref->second,
                                                  *a_.cur_type_env_, a_.cur_owner_struct_, span);
      if (const auto* st = std::get_if<StructType>(&a_.mod_.types.get(sty).kind))
        owner = st->name;
    }
    const std::string target = support::format("{}.{}", owner, fld.field);
    if (a_.fn_sigs_.contains(target))
      return build_direct_call(target, nullptr, std::move(site));
  }

  if (auto ety = a_.resolve_enum_target_type(fld.target, expected, span)) {
    if (*ety == a_.mod_.types.error_ty())
      return a_.error_expr(span);
    if (auto lit = lower_variant_call(*ety, fld.field, call.args, span))
      return lit;
  }
  // `mod.fn(args...)` / `mod.Struct(args...)`
  if (const auto* id = std::get_if<ast::IdentExpr>(&fld.target->kind)) {
    const std::string* imported =
        a_.lookup_local(id->name) == nullptr ? a_.find_import(id->name, span) : nullptr;
    if (imported != nullptr) {
      const std::string qname = a_.imported_item(*imported, fld.field, fld.target->span);
      if (a_.struct_decls_.contains(qname) || a_.enum_decls_.contains(qname) ||
          a_.alias_decls_.contains(qname)) {
        std::array<std::string_view, 2> path{id->name, fld.field};
        return lower_type_call(path, qname, std::move(site));
      }
      if (a_.fn_sigs_.contains(qname)) {
        return build_direct_call(qname, nullptr, std::move(site));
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
  if (const auto* pt = std::get_if<PointerType>(&a_.mod_.types.get(recv_ty).kind)) {
    recv_ty = pt->pointee;
  }
  if (auto e = Builtins(a_).lower_builtin_method(recv, recv_ty, fld.field, call, span))
    return e;
  if (auto e = IntegerMethods(a_).lower(recv, recv_ty, fld, call, span))
    return e;
  if (auto e = SimdMethods(a_).lower_method(recv, recv_ty, fld, call, span))
    return e;

  if (InterfaceValues values(a_); a_.is_type_param(recv_ty) || values.is_interface(recv_ty))
    return values.call(recv_ty, std::move(recv), fld.field, site);

  const auto& recv_kind = a_.mod_.types.get(recv_ty).kind;
  std::string owner;
  if (const auto* st = std::get_if<StructType>(&recv_kind))
    owner = st->name;
  else if (const auto* et = std::get_if<EnumType>(&recv_kind))
    owner = et->name;
  if (!owner.empty()) {
    const std::string mname = support::format("{}.{}", owner, fld.field);
    if (a_.fn_sigs_.contains(mname)) {
      if (fld.field == "drop") {
        // The owner would run the destructor a second time.
        a_.diag_.report(Code::S0026, "destructors cannot be called as methods", span,
                        "write 'drop(move value)'");
        return a_.error_expr(span);
      }
      return build_direct_call(mname, std::move(recv), std::move(site));
    }
  }
  if (fld.field == "dup")
    return lower_dup_call(std::move(recv), recv_ty, std::move(site));
  return nullptr;
}

std::string Calls::not_callable(const HirExpr& callee) const {
  if (callee.type == a_.mod_.types.error_ty() ||
      std::holds_alternative<FunctionType>(a_.mod_.types.get(callee.type).kind))
    return "";
  const auto* name = std::get_if<HirGlobalRef>(&callee.kind);
  if (name == nullptr || name->is_const || callee.type != a_.mod_.types.void_ty())
    return support::format("this value is '{}', not a function, so it cannot "
                           "be called",
                           a_.mod_.types.to_string(callee.type));
  static constexpr std::array<std::string_view, 5> kPrinters{"print", "println", "eprint",
                                                             "eprintln", "dbg"};
  if (std::ranges::find(kPrinters, name->name) != kPrinters.end())
    return "";
  return "this name is not a function, so it cannot be called";
}

std::unique_ptr<HirExpr> Calls::lower_value_call(const ast::CallExpr& call, source::SourceSpan span,
                                                 bool is_coro_spawn) {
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
        a_.diag_.report(Code::S0016, "dbg() expects exactly 1 argument", span);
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
    hc.returns_nothing = !is_coro_spawn && (gref->name == "print" || gref->name == "println" ||
                                            gref->name == "eprint" || gref->name == "eprintln");
  } else {
    if (const auto* ft = std::get_if<FunctionType>(&a_.mod_.types.get(callee->type).kind)) {
      ret_ty = ft->ret;
      // In a generic instance `()` may stand for a type parameter.
      hc.returns_nothing =
          !is_coro_spawn && ret_ty == a_.mod_.types.void_ty() && !a_.cur_fn_->is_monomorphized;
      for (std::size_t i = 0; i < call.args.size(); ++i) {
        const TypeId pty = i < ft->params.size() ? ft->params[i] : kInvalidTypeId;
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

} // namespace slang::sema
