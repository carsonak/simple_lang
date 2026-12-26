/// @file
/// @brief Implementation of InterfaceValues.

#include "interface_values.hpp"

#include "arguments.hpp"
#include "bounds.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "lengths.hpp"
#include "operator_methods.hpp"
#include "syntax_queries.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// Struct that stands for `Owned![T]` when `T` is an interface.
constexpr std::string_view kOwner = "std.core.OwnedObject";

} // namespace

std::string InterfaceValues::problem(const ast::InterfaceDecl& decl) {
  for (const ast::FunDecl* method : decl.methods) {
    if (method->params.empty() || !method->params[0].is_self)
      return support::format("'{}' has no 'self'", method->name);
    if (!method->params[0].is_ptr_self)
      return support::format("'{}' takes 'self' by value", method->name);
    if (!method->generics.empty())
      return support::format("'{}' has type parameters", method->name);
    const bool names_self = mentions_generic(method->ret_type, {"Self"}) ||
                            std::ranges::any_of(method->params, [](const ast::Param& p) {
                              return !p.is_self && mentions_generic(p.type, {"Self"});
                            });
    if (names_self)
      return support::format("'{}' mentions 'Self' after its 'self'", method->name);
  }
  return {};
}

TypeId InterfaceValues::named(const std::string& name, std::vector<TypeId> args, InterfaceUse use,
                              source::SourceSpan span) {
  const ast::InterfaceDecl& decl = *sema_.interface_decls_.at(name);
  auto& types = sema_.mod_.types;
  if (std::ranges::contains(args, types.error_ty()))
    return types.error_ty();
  if (args.size() != decl.generics.size()) {
    sema_.report_once(Code::S0009,
                      support::format("interface '{}' expects {} generic arguments, got {}",
                                      decl.name, decl.generics.size(), args.size()),
                      span);
    return types.error_ty();
  }
  if (use == InterfaceUse::None) {
    sema_.report_once(Code::S0062,
                      support::format("'{}' is an interface, not the type of a value", decl.name),
                      span,
                      support::format("write '*{0}' to lend a value, 'Owned![{0}]' to own "
                                      "one, or a type parameter 'T: {0}'",
                                      decl.name));
    return types.error_ty();
  }
  if (use == InterfaceUse::Value) {
    if (const std::string why = problem(decl); !why.empty()) {
      sema_.report_once(
          Code::S0063,
          support::format("'{}' cannot be used as a value: its method {}", decl.name, why), span,
          support::format("use it as a bound, as in 'fun f![T: {}](x: *T)'", decl.name));
      return types.error_ty();
    }
  }
  return types.intern_interface(sema_.interface_name_to_id_.at(name), name, std::move(args));
}

bool InterfaceValues::is_interface(TypeId type) const {
  return std::holds_alternative<InterfaceType>(sema_.mod_.types.get(type).kind);
}

TypeId InterfaceValues::behind(TypeId type) const {
  TypeId inside = kInvalidTypeId;
  if (const auto* pointer = std::get_if<PointerType>(&sema_.mod_.types.get(type).kind)) {
    inside = pointer->pointee;
  } else if (const auto origin = sema_.generic_origins_.find(type);
             origin != sema_.generic_origins_.end() && origin->second.base == kOwner) {
    inside = origin->second.args.front();
  }
  return inside != kInvalidTypeId && is_interface(inside) ? inside : kInvalidTypeId;
}

std::unique_ptr<HirExpr> InterfaceValues::convert(std::unique_ptr<HirExpr> value, TypeId to,
                                                  source::SourceSpan span) {
  auto& types = sema_.mod_.types;
  if (value->type == types.error_ty())
    return value;
  const TypeId iface = behind(to);
  const InterfaceType target = std::get<InterfaceType>(types.get(iface).kind);
  const auto reject = [&](std::string hint) {
    sema_.diag_.report(Code::S0034,
                       support::format("cannot convert '{}' to '{}'", types.to_string(value->type),
                                       types.to_string(to)),
                       span, std::move(hint));
    return sema_.error_expr(span);
  };
  const bool to_pointer = std::holds_alternative<PointerType>(types.get(to).kind);
  TypeId source = kInvalidTypeId;
  if (to_pointer) {
    value = sema_.to_plain_pointer(std::move(value));
    const bool is_mut = std::get<PointerType>(types.get(to).kind).is_mut;
    const auto* from = std::get_if<PointerType>(&types.get(value->type).kind);
    if (from == nullptr)
      return reject("take a pointer to it first, as in 'x.& as *Shape'");
    if (is_mut && !from->is_mut)
      return reject("take the pointer with '.&mut'");
    source = from->pointee;
    if (source == iface)
      return std::make_unique<HirExpr>(
          HirExpr{.type = to, .span = span, .kind = HirCast{.operand = std::move(value)}});
  } else {
    const auto origin = sema_.generic_origins_.find(value->type);
    if (origin == sema_.generic_origins_.end() || origin->second.base != "std.core.Owned")
      return reject("only an 'Owned' becomes an 'Owned' of an interface");
    source = origin->second.args.front();
  }
  const auto& kind = types.get(source).kind;
  const bool is_param = sema_.is_type_param(source);
  if (is_interface(source))
    return reject("the type of the value is not known here any more");
  if (!is_param && !std::holds_alternative<StructType>(kind) &&
      !std::holds_alternative<EnumType>(kind))
    return reject("only structs and enums have methods of their own");
  const Bound bound{.kind = Bound::Interface,
                    .iface = sema_.interface_name_to_type_.at(target.name),
                    .args = target.args};
  if (!Bounds(sema_).check_bound(source, bound, span))
    return sema_.error_expr(span);
  if (!to_pointer && !Bounds(sema_).mentions_param(source) &&
      type_holds_reference(sema_.mod_, source)) {
    sema_.diag_.report(Code::S0041,
                       support::format("a '{}' does not show that its '{}' may hold a "
                                       "reference",
                                       types.to_string(to), types.to_string(source)),
                       span, "use a type that owns its values, or lend it as a pointer");
    return sema_.error_expr(span);
  }
  if (!is_param) {
    const std::string owner =
        types.get(source).kind.index() == Type{.kind = StructType{}}.kind.index()
            ? std::get<StructType>(kind).name
            : std::get<EnumType>(kind).name;
    if (Bounds(sema_).is_dup_interface(bound.iface) && !sema_.fn_sigs_.contains(owner + ".dup")) {
      const std::string derived = Calls(sema_).ensure_derived_dup(source, span);
      sema_.call_edges_[sema_.cur_fn_->name].insert(derived);
    }
  }
  return std::make_unique<HirExpr>(HirExpr{
      .type = to,
      .span = span,
      .kind =
          HirInterfaceValue{.value = std::move(value), .source_type = source, .interface = iface}});
}

std::optional<std::map<TypeId, TypeId>> InterfaceValues::bound_method_env(TypeId self,
                                                                          const Bound& bound,
                                                                          const ast::FunDecl& decl,
                                                                          CallSite& site) {
  auto env = Bounds(sema_).interface_env(bound);
  if (decl.generics.empty()) {
    if (!site.generic_args.empty()) {
      sema_.report_once(Code::S0009, support::format("'{}' takes no type arguments", decl.name),
                        site.span);
      return std::nullopt;
    }
    return env;
  }

  std::vector<TypeId> gargs;
  if (!site.generic_args.empty()) {
    if (site.generic_args.size() != decl.generics.size()) {
      sema_.report_once(Code::S0009,
                        support::format("function '{}' expects {} generic arguments, got {}",
                                        decl.name, decl.generics.size(), site.generic_args.size()),
                        site.span);
      return std::nullopt;
    }
    for (const ast::TypeNode* arg : site.generic_args)
      gargs.push_back(Lengths(sema_).argument(arg, *sema_.cur_type_env_, sema_.cur_owner_struct_));
  } else if (auto inferred =
                 Generics(sema_).infer_generic_args(decl.generics, decl.params, site, decl.name)) {
    gargs = std::move(*inferred);
  } else {
    return std::nullopt;
  }

  if (std::ranges::contains(gargs, sema_.mod_.types.error_ty()))
    return std::nullopt;

  // Method bounds may name `Self` and the interface's own type parameters.
  const std::string iface_name =
      std::get<InterfaceType>(sema_.mod_.types.get(bound.iface).kind).name;
  std::map<std::string, TypeId> outer_env{{"Self", self}};
  const ast::InterfaceDecl& iface_decl = *sema_.interface_decls_.at(iface_name);
  for (std::size_t i = 0; i < iface_decl.generics.size() && i < bound.args.size(); ++i)
    outer_env[std::string(iface_decl.generics[i].name)] = bound.args[i];

  if (!Bounds(sema_).check_generic_bounds(decl.generics, gargs, module_prefix_of(iface_name),
                                          site.span, outer_env))
    return std::nullopt;

  for (std::size_t i = 0; i < decl.generics.size(); ++i)
    env[sema_.mod_.types.intern_type_param(std::string(decl.generics[i].name))] = gargs[i];
  return env;
}

std::unique_ptr<HirExpr> InterfaceValues::call(TypeId self, std::unique_ptr<HirExpr> recv,
                                               std::string_view method, CallSite& site) {
  auto& types = sema_.mod_.types;
  const bool is_value = is_interface(self);
  std::vector<Bound> bounds;
  if (is_value) {
    const InterfaceType type = std::get<InterfaceType>(types.get(self).kind);
    bounds.push_back(Bound{.kind = Bound::Interface,
                           .iface = sema_.interface_name_to_type_.at(type.name),
                           .args = type.args});
  } else if (const auto declared = sema_.param_bounds_.find(self);
             declared != sema_.param_bounds_.end()) {
    bounds = declared->second;
  }
  for (const Bound& bound : bounds) {
    if (bound.kind != Bound::Interface) {
      if (method == "dup" && sema_.has_bound(self, Bound::Copy)) {
        if (!site.generic_args.empty()) {
          sema_.report_once(Code::S0009, "'dup' takes no type arguments", site.span);
          return sema_.error_expr(site.span);
        }
        if (!site.args.empty()) {
          sema_.report_once(
              Code::S0016, support::format("'dup' expects 0 argument(s), got {}", site.args.size()),
              site.span);
          return sema_.error_expr(site.span);
        }
        HirCall made;
        made.callee_name = "$slang_bound_method";
        made.is_coro_spawn = site.is_coro_spawn;
        made.type_arg = types.intern_function(FunctionType{.params = {recv->type}, .ret = self});
        made.args.push_back(std::move(recv));
        return std::make_unique<HirExpr>(
            HirExpr{.type = made.is_coro_spawn ? types.intern_task(self) : self,
                    .span = site.span,
                    .kind = std::move(made)});
      }
      continue;
    }
    const std::uint32_t iface_id = std::get<InterfaceType>(types.get(bound.iface).kind).iface_id;

    // Copied, since substituting can instantiate types.
    const auto methods = sema_.mod_.interfaces[iface_id].methods;
    const auto found = std::ranges::find(methods, method, &HirInterfaceMethod::name);
    if (found == methods.end())
      continue;
    const auto& declared = sema_.interface_decls_.at(sema_.mod_.interfaces[iface_id].name)->methods;
    const ast::FunDecl& decl = **std::ranges::find(declared, method, &ast::FunDecl::name);

    // By place: each type may have its own names for the parameters.
    if (!bind_positional_arguments(site, found->params.size(), found->is_variadic, method,
                                   sema_.derived_code_, sema_.diag_))
      return sema_.error_expr(site.span);
    const auto env = bound_method_env(self, bound, decl, site);
    if (!env)
      return sema_.error_expr(site.span);
    FunctionType type{.params = {},
                      .ret = Bounds(sema_).substitute(found->ret, self, bound.iface, *env)};
    HirCall made;
    made.callee_name = "$slang_bound_method";
    made.is_coro_spawn = site.is_coro_spawn;
    made.returns_nothing = !site.is_coro_spawn && decl.ret_type == nullptr;
    if (is_value) {
      if (!site.is_coro_spawn)
        sema_.cur_fn_->is_suspending = true;
      made.callee_name = kInterfaceCall;
      made.interface_method = static_cast<std::uint32_t>(found - methods.begin());
      for (const auto& option : site.options) {
        if (option.name == "region")
          made.region_override = sema_.lower_region_option(option.value);
      }
      type.params.push_back(types.intern_pointer(self, found->is_mut));
      recv = lend(std::move(recv), type.params[0], found->is_mut);
    } else {
      type.params.push_back(recv->type);
    }
    made.args.push_back(std::move(recv));
    site.lowered.resize(site.args.size());
    for (std::size_t i = 0; i < site.args.size(); ++i) {
      const TypeId want = Bounds(sema_).substitute(found->params[i], self, bound.iface, *env);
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
                    support::format("'{}' has no method '{}'", types.to_string(self), method),
                    site.span,
                    is_value ? ""
                             : "only a bound on the type parameter can promise "
                               "one");
  for (const ast::Expr* arg : site.args)
    sema_.lower_expr(arg, kInvalidTypeId);
  return sema_.error_expr(site.span);
}

std::unique_ptr<HirExpr> InterfaceValues::lend(std::unique_ptr<HirExpr> recv, TypeId pointer,
                                               bool is_mut) {
  // A place of this type is always behind a pointer.
  if (!is_interface(recv->type))
    return sema_.to_read_only(sema_.wrap_implicit_conversion(std::move(recv), pointer), pointer);
  if (is_mut)
    OperatorMethods(sema_).make_writable(*recv);
  auto* place = std::get_if<HirDeref>(&recv->kind);
  return place != nullptr ? std::move(place->target) : std::move(recv);
}

} // namespace slang::sema
