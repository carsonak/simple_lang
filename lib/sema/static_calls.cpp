/// @file
/// @brief Functions called on a type rather than a value.

#include "static_calls.hpp"

#include "arguments.hpp"
#include "bounds.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "interface_values.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <string>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;
using diag::Code;

namespace {

/// @brief Tells whether @p name is the name of a built-in number type.
/// @param name A name as written.
/// @return `true` for `i8` to `i65535`, `u..`, `isize`, `usize`, `f32`, `f64`, `bigint`, `bigrat`,
///         and `bigfloat`.
bool is_number_name(std::string_view name) {
  if (name == "isize" || name == "usize" || name == "f32" || name == "f64" || name == "bigint" ||
      name == "bigrat" || name == "bigfloat")
    return true;
  return name.size() >= 2 && (name[0] == 'i' || name[0] == 'u') && name[1] != '0' &&
         std::ranges::all_of(name.substr(1), [](char c) {
           return std::isdigit(static_cast<unsigned char>(c)) != 0;
         });
}

} // namespace

bool StaticCalls::is_parsed_number(TypeId type) const {
  const TypeTable& types = sema_.mod_.types;
  const auto& kind = types.get(type).kind;
  return std::holds_alternative<SignedIntType>(kind) ||
         std::holds_alternative<UnsignedIntType>(kind) || std::holds_alternative<FloatType>(kind) ||
         type == types.bigint_ty() || type == types.bigrat_ty() || type == types.bigfloat_ty();
}

std::optional<TypeId> StaticCalls::named_type(const ast::Expr* target, std::string_view method) {
  const auto* id = std::get_if<ast::IdentExpr>(&target->kind);
  if (id == nullptr || !id->generic_args.empty() || sema_.lookup_local(id->name) != nullptr)
    return std::nullopt;
  if (const auto param = sema_.cur_type_env_->find(std::string(id->name));
      param != sema_.cur_type_env_->end())
    return param->second;
  if (method != "from_str" && method != "min" && method != "max")
    return std::nullopt;
  if (!is_number_name(id->name))
    return std::nullopt;
  std::array<std::string_view, 1> path{id->name};
  const ast::TypeNode node{.span = target->span,
                           .kind = ast::NamedType{.path = path, .generic_args = {}}};
  return sema_.resolve_type(&node, *sema_.cur_type_env_, sema_.cur_owner_struct_);
}

std::unique_ptr<HirExpr> StaticCalls::lower(const ast::FieldExpr& fld, CallSite& site) {
  const auto type = named_type(fld.target, fld.field);
  if (!type)
    return nullptr;
  const TypeTable& types = sema_.mod_.types;
  if (*type == types.error_ty())
    return sema_.error_expr(site.span);
  if (sema_.is_type_param(*type))
    return through_bounds(*type, fld.field, site);
  const auto& kind = types.get(*type).kind;
  std::string owner;
  if (const auto* st = std::get_if<StructType>(&kind))
    owner = st->name;
  else if (const auto* et = std::get_if<EnumType>(&kind))
    owner = et->name;
  if (!owner.empty()) {
    const std::string target = support::format("{}.{}", owner, fld.field);
    if (sema_.fn_sigs_.contains(target))
      return Calls(sema_).build_direct_call(target, nullptr, std::move(site));
  } else if (fld.field == "from_str" && is_parsed_number(*type)) {
    return parse_number(*type, site);
  } else if ((fld.field == "min" || fld.field == "max") &&
             (std::holds_alternative<SignedIntType>(kind) ||
              std::holds_alternative<UnsignedIntType>(kind) ||
              std::holds_alternative<FloatType>(kind))) {
    if (!site.args.empty()) {
      sema_.diag_.report(Code::S0016, support::format("'{}' takes no arguments", fld.field),
                         site.span);
      return sema_.error_expr(site.span);
    }
    const bool is_max = fld.field == "max";
    if (const auto* si = std::get_if<SignedIntType>(&kind)) {
      const bigint::BigInt half = bigint::BigInt(1) << (si->bits - 1);
      const bigint::BigInt val = is_max ? (half - bigint::BigInt(1)) : -half;
      return std::make_unique<HirExpr>(HirExpr{
          .type = *type,
          .span = site.span,
          .kind = HirIntLit{.value = val},
      });
    }
    if (const auto* ui = std::get_if<UnsignedIntType>(&kind)) {
      const bigint::BigInt val =
          is_max ? ((bigint::BigInt(1) << ui->bits) - bigint::BigInt(1)) : bigint::BigInt(0);
      return std::make_unique<HirExpr>(HirExpr{
          .type = *type,
          .span = site.span,
          .kind = HirIntLit{.value = val},
      });
    }
    const auto& fl = std::get<FloatType>(kind);
    const double bound = fl.bits == 32 ? static_cast<double>(std::numeric_limits<float>::max())
                                       : std::numeric_limits<double>::max();
    return std::make_unique<HirExpr>(HirExpr{
        .type = *type,
        .span = site.span,
        .kind = HirFloatLit{.value = is_max ? bound : -bound},
    });
  }
  sema_.report_once(Code::S0030,
                    support::format("'{}' has no function '{}'", types.to_string(*type), fld.field),
                    site.span);
  for (const ast::Expr* arg : site.args)
    sema_.lower_expr(arg, kInvalidTypeId);
  return sema_.error_expr(site.span);
}

std::unique_ptr<HirExpr> StaticCalls::through_bounds(TypeId param, std::string_view method,
                                                     CallSite& site) {
  auto& types = sema_.mod_.types;
  std::vector<Bound> bounds;
  if (const auto declared = sema_.param_bounds_.find(param); declared != sema_.param_bounds_.end())
    bounds = declared->second;
  for (const Bound& bound : bounds) {
    if (bound.kind != Bound::Interface)
      continue;
    const std::uint32_t iface_id = std::get<InterfaceType>(types.get(bound.iface).kind).iface_id;

    // Copied, since substituting can instantiate types.
    const auto methods = sema_.mod_.interfaces[iface_id].methods;
    const auto found = std::ranges::find(methods, method, &HirInterfaceMethod::name);
    if (found == methods.end())
      continue;
    const auto& declared = sema_.interface_decls_.at(sema_.mod_.interfaces[iface_id].name)->methods;
    const ast::FunDecl& decl = **std::ranges::find(declared, method, &ast::FunDecl::name);
    if (!bind_positional_arguments(site, found->params.size(), found->is_variadic, method,
                                   sema_.derived_code_, sema_.diag_))
      return sema_.error_expr(site.span);
    const auto env = InterfaceValues(sema_).bound_method_env(param, bound, decl, site);
    if (!env)
      return sema_.error_expr(site.span);

    // Each instance calls the function of its type; this call only stands for them while the
    // generic body is checked.
    FunctionType type{.params = {},
                      .ret = Bounds(sema_).substitute(found->ret, param, bound.iface, *env)};
    HirCall made;
    made.callee_name = "$slang_bound_method";
    made.is_coro_spawn = site.is_coro_spawn;
    made.returns_nothing = !site.is_coro_spawn && decl.ret_type == nullptr;
    site.lowered.resize(site.args.size());
    for (std::size_t i = 0; i < site.args.size(); ++i) {
      const TypeId want = Bounds(sema_).substitute(found->params[i], param, bound.iface, *env);
      type.params.push_back(want);
      if (found->is_variadic && i + 1 == found->params.size()) {
        made.args.push_back(
            Calls(sema_).lower_variadic_arg(site.args[i], std::move(site.lowered[i]), want));
      } else {
        made.args.push_back(site.lowered[i] != nullptr
                                ? sema_.wrap_implicit_conversion(std::move(site.lowered[i]), want)
                                : sema_.lower_expr(site.args[i], want));
      }
    }
    const TypeId result = type.ret;
    made.type_arg = types.intern_function(std::move(type));
    return std::make_unique<HirExpr>(
        HirExpr{.type = made.is_coro_spawn ? types.intern_task(result) : result,
                .span = site.span,
                .kind = std::move(made)});
  }
  sema_.report_once(Code::S0030,
                    support::format("'{}' has no function '{}'", types.to_string(param), method),
                    site.span, "only a bound on the type parameter can promise one");
  for (const ast::Expr* arg : site.args)
    sema_.lower_expr(arg, kInvalidTypeId);
  return sema_.error_expr(site.span);
}

std::unique_ptr<HirExpr> StaticCalls::parse_number(TypeId type, CallSite& site) {
  const TypeTable& types = sema_.mod_.types;
  std::string target;
  if (std::holds_alternative<SignedIntType>(types.get(type).kind) ||
      std::holds_alternative<UnsignedIntType>(types.get(type).kind)) {
    // One generic body serves every width.
    target = Generics(sema_).instantiate_generic_fun("std.core.int_from_str", {type}, site.span);
    if (target.empty())
      return sema_.error_expr(site.span);
  } else if (type == types.f64_ty()) {
    target = "std.core.f64_from_str";
  } else if (type == types.f32_ty()) {
    target = "std.core.f32_from_str";
  } else if (type == types.bigint_ty()) {
    target = "std.core.bigint_from_str";
  } else if (type == types.bigrat_ty()) {
    target = "std.core.bigrat_from_str";
  } else {
    target = "std.core.bigfloat_from_str";
  }
  site.is_chosen = true;
  return Calls(sema_).build_direct_call(target, nullptr, std::move(site));
}

} // namespace slang::sema
