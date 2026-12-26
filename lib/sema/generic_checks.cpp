/// @file
/// @brief Checks the bodies of generic functions and types for every type that their bounds allow.

#include "bounds.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "interface_values.hpp"
#include "lengths.hpp"
#include "module_analyzer.hpp"
#include "outside_methods.hpp"
#include "syntax_queries.hpp"
#include "zero_needs.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

bool Bounds::check_generic_bounds(std::span<const ast::GenericParam> gparams,
                                  const std::vector<TypeId>& gargs,
                                  const std::string& module_prefix,
                                  std::optional<source::SourceSpan> span,
                                  const std::map<std::string, TypeId>& outer_env) {
  // Bounds name interfaces from the declaring module, not the caller's.
  const ScopedModulePrefix in_module(a_.cur_module_prefix_, module_prefix);
  std::map<std::string, TypeId> env = outer_env;
  for (std::size_t i = 0; i < gparams.size() && i < gargs.size(); ++i)
    env[std::string(gparams[i].name)] = gargs[i];
  bool ok = true;
  for (std::size_t i = 0; i < gparams.size() && i < gargs.size(); ++i) {
    bool takes_length = false;
    if (InterfaceValues(a_).is_interface(gargs[i])) {
      ok = false;
      if (span)
        a_.report_once(Code::S0062,
                       support::format("'{}' cannot stand for the interface '{}', "
                                       "which is no type of a value",
                                       gparams[i].name, a_.mod_.types.to_string(gargs[i])),
                       *span, "write the function for a pointer to the interface");
      continue;
    }
    for (const ast::TypeNode* node : gparams[i].bounds) {
      const auto bound = resolve_bound(node, env);
      takes_length |= bound && bound->kind == Bound::Length;
      ok = bound && check_bound(gargs[i], *bound, span) && ok;
    }
    if (ok && !takes_length && Lengths(a_).is_length(gargs[i])) {
      ok = false;
      if (span)
        a_.report_once(Code::S0008,
                       support::format("'{}' is a length, but '{}' stands for a type",
                                       a_.mod_.types.to_string(gargs[i]), gparams[i].name),
                       *span);
    }
  }
  return ok;
}

std::vector<TypeId> Bounds::declare_params(std::span<const ast::GenericParam> generics,
                                           std::map<std::string, TypeId>& env) {
  std::vector<TypeId> params;
  for (const auto& g : generics) {
    const TypeId id = a_.mod_.types.intern_type_param(std::string(g.name));
    params.push_back(id);
    env[std::string(g.name)] = id;
    a_.param_bounds_.erase(id);
  }
  for (std::size_t i = 0; i < generics.size(); ++i) {
    for (const ast::TypeNode* node : generics[i].bounds) {
      if (auto bound = resolve_bound(node, env))
        a_.param_bounds_[params[i]].push_back(std::move(*bound));
    }
  }
  return params;
}

void Bounds::check_body(const std::string& name, const ast::FunDecl* decl, const std::string& owner,
                        const std::map<std::string, TypeId>& env) {
  if (decl->body != nullptr) {
    const ZeroNeedCheck::Scope noted(a_, ZeroUser{.function = decl}, env);
    a_.lower_function(name, decl, owner, env, false);
  }
  check_defaults(name, decl, owner, env);
}

void Bounds::check_defaults(const std::string& name, const ast::FunDecl* decl,
                            const std::string& owner, const std::map<std::string, TypeId>& env) {
  if (!a_.checked_defaults_.insert(decl).second)
    return;
  for (std::size_t i = 0; i < decl->params.size(); ++i) {
    const ast::Param& param = decl->params[i];
    if (param.default_value == nullptr)
      continue;
    const ZeroNeedCheck::Scope noted(a_, ZeroUser{.function = decl, .default_of = i}, env);
    if (default_reads_params(*decl, i)) {
      const std::string computes = Calls(a_).declare_default(name, i);
      a_.lower_function(computes, a_.fn_sigs_.at(computes).ast, owner, env, false);
      continue;
    }

    // A function without parameters, since this default uses none.
    const ast::Stmt* use = a_.derived_code_.make<ast::Stmt>(
        ast::Stmt{.span = param.span,
                  .kind = ast::VarDeclStmt{.is_const = true,
                                           .name = param.name,
                                           .tuple_names = {},
                                           .type = param.type,
                                           .init = param.default_value}});
    const auto* body = a_.derived_code_.make<ast::BlockStmt>(ast::BlockStmt{
        .label = {}, .stmts = a_.derived_code_.alloc_span(std::vector{use}), .span = param.span});
    ast::FunDecl alone = *decl;
    alone.params = {};
    alone.ret_type = nullptr;
    alone.body = body;
    FnSig sig = a_.fn_sigs_.at(name);
    sig.param_types.clear();
    sig.ret_type = a_.mod_.types.void_ty();
    sig.ast = a_.derived_code_.make<ast::FunDecl>(alone);
    const std::string own_name = support::format("{}$default${}", name, param.name);
    a_.fn_sigs_[own_name] = sig;
    a_.lower_function(own_name, sig.ast, owner, env, false);
  }
}

void Bounds::check_concrete_defaults() {
  std::vector<std::string> names;
  for (const auto& [name, sig] : a_.fn_sigs_) {
    if (!sig.is_generic && sig.ast != nullptr && !a_.checked_defaults_.contains(sig.ast))
      names.push_back(name);
  }
  static const std::map<std::string, TypeId> kNoTypes;
  for (const std::string& name : names) {
    const FnSig sig = a_.fn_sigs_.at(name);
    const auto env = a_.method_type_envs_.find(name);
    check_defaults(name, sig.ast, sig.owner_struct,
                   env != a_.method_type_envs_.end() ? env->second : kNoTypes);
  }
}

void Bounds::check_generic_methods(const std::string& owner,
                                   std::span<const ast::FunDecl* const> methods,
                                   const std::map<std::string, TypeId>& outer) {
  const auto outer_bounds = a_.param_bounds_;
  for (const ast::FunDecl* m : methods) {
    if (m->generics.empty() && !OutsideMethods::has_owner_bounds(*m))
      continue;
    const std::string name = support::format("{}.{}", owner, m->name);
    auto env = m->owner.empty() ? outer : a_.method_type_envs_.at(name);
    a_.param_bounds_ = outer_bounds;
    const ScopedModulePrefix in_module(a_.cur_module_prefix_, module_prefix_of(owner));
    OutsideMethods(a_).add_owner_bounds(*m, env);
    declare_params(m->generics, env);
    FnSig sig = a_.fn_sigs_.at(name);
    a_.resolve_fun_signature(sig, env, owner);
    a_.fn_sigs_[name + "$check"] = sig;
    check_body(name + "$check", m, owner, env);
  }
  a_.param_bounds_ = outer_bounds;
}

void Bounds::check_generic_types() {
  struct Template {
    std::map<std::string, TypeId> env = {};
    std::map<TypeId, std::vector<Bound>> bounds = {};
    std::vector<const ast::FunDecl*> methods = {};
  };

  std::map<std::string, Template> templates;
  // Methods are only queued while some function is being lowered.
  HirFunction nowhere;
  const auto instantiate = [&](const std::string& base, const auto* decl) {
    if (decl->generics.empty())
      return;
    a_.param_bounds_.clear();
    Template t;
    const ScopedModulePrefix in_module(a_.cur_module_prefix_, module_prefix_of(base));
    const auto params = declare_params(decl->generics, t.env);
    t.bounds = a_.param_bounds_;
    t.methods = OutsideMethods(a_).methods_of(base, decl->methods);
    a_.cur_fn_ = &nowhere;
    TypeId self = kInvalidTypeId;
    if constexpr (std::is_same_v<std::decay_t<decltype(*decl)>, ast::StructDecl>)
      self = Generics(a_).instantiate_generic_struct(base, decl, params, decl->span);
    else
      self = Generics(a_).instantiate_generic_enum(base, decl, params, decl->span);
    a_.cur_fn_ = nullptr;
    if (self != a_.mod_.types.error_ty())
      templates.emplace(a_.mod_.types.mangle(base, params), std::move(t));
  };
  for (const auto& [name, decl] : a_.struct_decls_)
    instantiate(name, decl);
  for (const auto& [name, decl] : a_.enum_decls_)
    instantiate(name, decl);

  // One template may have instantiated another, so all of the queue belongs to them. Lowering a
  // body can grow it.
  std::set<std::string> checked;
  // NOLINTNEXTLINE(modernize-loop-convert): it grows in the loop
  for (std::size_t i = 0; i < a_.pending_mono_funs_.size(); ++i) {
    const PendingMonoFun body = a_.pending_mono_funs_[i];
    const auto t = templates.find(body.owner_struct);
    // Those with bounds of their own are checked below, as written.
    if (t == templates.end() || OutsideMethods::has_owner_bounds(*body.ast) ||
        !checked.insert(body.canonical_name).second)
      continue;
    a_.param_bounds_ = t->second.bounds;
    check_body(body.canonical_name, body.ast, body.owner_struct, body.type_env);
  }
  for (const auto& [owner, t] : templates) {
    a_.param_bounds_ = t.bounds;
    check_generic_methods(owner, t.methods, t.env);
  }
}

void Bounds::check_generic_functions() {
  std::vector<std::string> names;
  for (const auto& [name, sig] : a_.fn_sigs_) {
    if (sig.is_generic && sig.owner_struct.empty() && sig.ast != nullptr)
      names.push_back(name);
  }
  for (const std::string& name : names) {
    a_.param_bounds_.clear();
    std::map<std::string, TypeId> env;
    FnSig sig = a_.fn_sigs_.at(name);
    const ScopedModulePrefix in_module(a_.cur_module_prefix_, sig.module_prefix);
    declare_params(sig.ast->generics, env);
    a_.resolve_fun_signature(sig, env, {});
    sig.is_generic = false;
    a_.fn_sigs_[name + "$check"] = sig;
    check_body(name + "$check", sig.ast, {}, env);
  }
  a_.param_bounds_.clear();
  for (const auto& [name, decl] : a_.struct_decls_) {
    if (decl->generics.empty())
      check_generic_methods(name, OutsideMethods(a_).methods_of(name, decl->methods), {});
  }
  for (const auto& [name, decl] : a_.enum_decls_) {
    if (decl->generics.empty())
      check_generic_methods(name, OutsideMethods(a_).methods_of(name, decl->methods), {});
  }
}

} // namespace slang::sema
