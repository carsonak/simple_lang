/// @file
/// @brief Whether a type has the methods that an interface asks for.

#include "bounds.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "outside_methods.hpp"
#include "static_calls.hpp"
#include "syntax_queries.hpp"
#include "zero_needs.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"
#include "slang/support/target_features.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::map<TypeId, TypeId> Bounds::interface_env(const Bound& bound) {
  std::map<TypeId, TypeId> env;
  const auto& name = std::get<InterfaceType>(a_.mod_.types.get(bound.iface).kind).name;
  const auto decl = a_.interface_decls_.find(name);
  if (decl == a_.interface_decls_.end())
    return env;
  for (std::size_t i = 0; i < decl->second->generics.size() && i < bound.args.size(); ++i) {
    env[a_.mod_.types.intern_type_param(std::string(decl->second->generics[i].name))] =
        bound.args[i];
  }
  return env;
}

std::string Bounds::signature_text(std::span<const TypeId> params, TypeId ret,
                                   bool is_variadic) const {
  std::string out = "fun(";
  for (std::size_t i = 0; i < params.size(); ++i)
    out += (i == 0 ? "" : ", ") + a_.mod_.types.to_string(params[i]);
  out += is_variadic ? ", ...)" : ")";
  if (ret != a_.mod_.types.void_ty())
    out += " -> " + a_.mod_.types.to_string(ret);
  return out;
}

FnSig Bounds::as_interface_declares(FnSig sig, TypeId concrete, const Bound& bound,
                                    const std::string& method, std::string& problem) {
  const std::uint32_t iface_id =
      std::get<InterfaceType>(a_.mod_.types.get(bound.iface).kind).iface_id;
  const std::string iface = a_.mod_.interfaces[iface_id].name;
  const ast::InterfaceDecl& iface_decl = *a_.interface_decls_.at(iface);
  const auto generics =
      (*std::ranges::find(iface_decl.methods, method, &ast::FunDecl::name))->generics;
  if (generics.size() != sig.ast->generics.size()) {
    problem = support::format("'{}' has {} type parameter(s), not {}", method,
                              sig.ast->generics.size(), generics.size());
    return sig;
  }
  if (generics.empty())
    return sig;
  std::map<std::string, TypeId> names{{"Self", concrete}};
  for (std::size_t i = 0; i < iface_decl.generics.size() && i < bound.args.size(); ++i)
    names[std::string(iface_decl.generics[i].name)] = bound.args[i];
  std::vector<TypeId> params;
  {
    const ScopedModulePrefix in_module(a_.cur_module_prefix_, module_prefix_of(iface));
    params = declare_params(generics, names);
  }
  auto env = a_.method_type_envs_.at(sig.name);
  auto impl_outer = env;
  impl_outer["Self"] = concrete;
  for (std::size_t i = 0; i < params.size(); ++i)
    env[std::string(sig.ast->generics[i].name)] = params[i];
  // The body may need a zero value that the interface does not promise.
  std::set<TypeId> started;
  const bool lacks_zero =
      ZeroNeedCheck(a_).missing(ZeroUser{.function = sig.ast}, env, &started).has_value() ||
      std::ranges::any_of(started, [this](TypeId t) { return !a_.has_bound(t, Bound::Zero); });
  if (lacks_zero || !check_generic_bounds(sig.ast->generics, params, sig.module_prefix,
                                          std::nullopt, impl_outer)) {
    problem = support::format("'{}' asks more of its type parameters than the interface promises{}",
                              method, lacks_zero ? ", namely a zero value ('Zero')" : "");
    return sig;
  }
  const ScopedModulePrefix in_module(a_.cur_module_prefix_, sig.module_prefix);
  a_.resolve_fun_signature(sig, env, sig.owner_struct);
  return sig;
}

/// @brief How a method takes the value it is called on, as it is written in a program.
/// @param method Declaration of a method or of a function without `self`.
/// @return For example `self: *Self`, or `no 'self'`.
static std::string_view receiver_of(const ast::FunDecl& method) {
  if (method.params.empty() || !method.params[0].is_self)
    return "no 'self'";
  if (!method.params[0].is_ptr_self)
    return "'self: Self'";
  return method.params[0].is_mut_self ? "'self: *mut Self'" : "'self: *Self'";
}

/// @brief Compares what a call through an interface relies on besides the types.
/// @param method Method of the type.
/// @param declared What the interface promises.
/// @param features Processor features that every processor of the target has.
/// @return What is wrong, or empty. Asking for less, `*Self` for `*mut Self`, is fine.
static std::string receiver_problem(const ast::FunDecl& method, const ast::FunDecl& declared,
                                    const std::set<std::string>& features) {
  const std::string_view have = receiver_of(method);
  const std::string_view want = receiver_of(declared);
  const bool asks_less = want == "'self: *mut Self'" && have == "'self: *Self'";
  if (have != want && !asks_less)
    return support::format("'{}' has {}, not {}", declared.name, have, want);
  if (is_unsafe_to_call(&method))
    return support::format("'{}' is marked '@[unsafe(call)]', which the interface does not say",
                           declared.name);
  for (const ast::Attribute& mark : method.attrs) {
    if (mark.name != "target_feature")
      continue;
    std::string unknown;
    for (const std::string& feature :
         support::parse_target_feature_list(mark.arg, unknown).value_or(std::vector<std::string>{}))
      if (!features.contains(feature))
        return support::format("'{}' needs the processor feature '{}', which the interface does "
                               "not say",
                               declared.name, feature);
  }
  return {};
}

std::vector<std::string> Bounds::interface_problems(TypeId concrete, const Bound& bound) {
  const std::uint32_t iface_id =
      std::get<InterfaceType>(a_.mod_.types.get(bound.iface).kind).iface_id;
  // Method calls go through pointers, so `*mut T` can stand in for `T`.
  if (const auto* ptr = std::get_if<PointerType>(&a_.mod_.types.get(concrete).kind);
      ptr != nullptr && ptr->is_mut)
    concrete = ptr->pointee;
  const std::string iface_name = a_.mod_.interfaces[iface_id].name;
  if (iface_name == "Drop" && type_needs_drop(a_.mod_, concrete))
    return {};
  if (iface_name == "std.core.FromStr" && StaticCalls(a_).is_parsed_number(concrete))
    return {};
  std::string owner;
  const auto& kind = a_.mod_.types.get(concrete).kind;
  if (const auto* st = std::get_if<StructType>(&kind))
    owner = a_.mod_.structs[st->struct_id].name;
  else if (const auto* et = std::get_if<EnumType>(&kind))
    owner = a_.mod_.enums[et->enum_id].name;

  if (iface_name == "std.core.Dup") {
    if (const auto* st = std::get_if<StructType>(&kind);
        st != nullptr && a_.mod_.structs[st->struct_id].no_dup)
      return {"marked '@[no_dup]'"};
    if (const auto* et = std::get_if<EnumType>(&kind);
        et != nullptr && a_.mod_.enums[et->enum_id].no_dup)
      return {"marked '@[no_dup]'"};
    const bool has_own_dup = !owner.empty() && a_.fn_sigs_.contains(owner + ".dup");
    if (!has_own_dup)
      return dup_problems(concrete, bound);
    const auto entry = a_.deciding_.emplace(concrete, kDupDecidingTag);
    if (!entry.second)
      return {};
  }

  const auto env = interface_env(bound);
  std::vector<std::string> problems;
  // Copied, since substituting can instantiate types.
  const auto methods = a_.mod_.interfaces[iface_id].methods;
  for (const auto& req : methods) {
    std::vector<TypeId> want;
    want.reserve(req.params.size());
    for (const TypeId p : req.params)
      want.push_back(substitute(p, concrete, bound.iface, env));
    const TypeId ret = substitute(req.ret, concrete, bound.iface, env);
    const std::string name = support::format("{}.{}", owner, req.name);
    const auto found = a_.fn_sigs_.find(name);
    const bool exists = !owner.empty() && found != a_.fn_sigs_.end() &&
                        (!OutsideMethods(a_).is_bounded(*found->second.ast) ||
                         OutsideMethods(a_).meets_owner_bounds(name, std::nullopt));
    if (exists && found->second.is_generic && found->second.ast->generics.empty())
      OutsideMethods(a_).make_bounded_method(name, found->second.ast->span);
    if (!exists) {
      problems.push_back(
          support::format("missing method '{}': {}", req.name, signature_text(want, ret)));
      continue;
    }
    const auto& declared = a_.interface_decls_.at(iface_name)->methods;
    std::string problem = receiver_problem(
        *found->second.ast,
        **std::ranges::find(declared, std::string_view(req.name), &ast::FunDecl::name),
        a_.target_info_.features);
    if (!problem.empty()) {
      problems.push_back(std::move(problem));
      continue;
    }
    const auto outer_bounds = a_.param_bounds_;
    const FnSig sig = as_interface_declares(found->second, concrete, bound, req.name, problem);
    a_.param_bounds_ = outer_bounds;
    if (!problem.empty()) {
      problems.push_back(std::move(problem));
      continue;
    }
    const std::size_t self_count = !sig.ast->params.empty() && sig.ast->params[0].is_self ? 1 : 0;
    const std::vector<TypeId> have(
        sig.param_types.begin() + static_cast<std::ptrdiff_t>(self_count), sig.param_types.end());
    const bool have_variadic = !sig.ast->params.empty() && sig.ast->params.back().is_variadic;
    if (have != want || sig.ret_type != ret) {
      problems.push_back(support::format("'{}' is {}, not {}", req.name,
                                         signature_text(have, sig.ret_type),
                                         signature_text(want, ret)));
    } else if (have_variadic != req.is_variadic) {
      problems.push_back(
          req.is_variadic
              ? support::format("'{}' must declare its last parameter with '...' as the interface "
                                "does",
                                req.name)
              : support::format("'{}' declares its last parameter with '...', which the interface "
                                "does not",
                                req.name));
    }
  }
  if (iface_name == "std.core.Dup")
    a_.deciding_.erase(std::pair{concrete, kDupDecidingTag});
  return problems;
}

} // namespace slang::sema
