/// @file
/// @brief Resolves what declarations hold, once every type is known: fields, variants, methods and
///        signatures.

#include "bounds.hpp"
#include "constants.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "outside_methods.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

void ModuleAnalyzer::declare_contents(const std::string& name) {
  if (!declared_contents_.insert(name).second)
    return;
  if (const auto decl = struct_decls_.find(name); decl != struct_decls_.end())
    populate_concrete_struct(name, decl->second, {});
  else
    populate_concrete_enum(name, enum_decls_.at(name), {});
}

void ModuleAnalyzer::declare_parts_of(TypeId type) {
  if (contents_are_declared_)
    return;
  std::set<TypeId> seen;
  std::vector<TypeId> open{type};
  const auto declare = [this](const std::string& name) {
    if (struct_name_to_id_.contains(name) ? struct_decls_.contains(name)
                                          : enum_decls_.contains(name))
      declare_contents(name);
  };
  while (!open.empty()) {
    const TypeId next = open.back();
    open.pop_back();
    if (next == kInvalidTypeId || !seen.insert(next).second)
      continue;
    // By value, since declaring something adds types.
    const auto kind = mod_.types.get(next).kind;
    if (const auto* st = std::get_if<StructType>(&kind)) {
      // A copy of the name, since declaring fills in the very struct that has it.
      declare(std::string(mod_.structs[st->struct_id].name));
      for (const HirStructField& field : mod_.structs[st->struct_id].fields)
        open.push_back(field.type);
    } else if (const auto* et = std::get_if<EnumType>(&kind)) {
      declare(std::string(mod_.enums[et->enum_id].name));
      for (const HirEnumVariant& variant : mod_.enums[et->enum_id].variants)
        open.insert(open.end(), variant.payload.begin(), variant.payload.end());
    } else if (const auto* array = std::get_if<ArrayType>(&kind)) {
      open.push_back(array->elem);
    } else if (const auto* tuple = std::get_if<TupleType>(&kind)) {
      open.insert(open.end(), tuple->elems.begin(), tuple->elems.end());
    } else if (const auto* one_of = std::get_if<UnionType>(&kind)) {
      open.insert(open.end(), one_of->members.begin(), one_of->members.end());
    }
  }
}

void ModuleAnalyzer::populate_concrete_struct(const std::string& canonical_name,
                                              const ast::StructDecl* decl,
                                              const std::map<std::string, TypeId>& type_env) {
  const auto dot_pos = canonical_name.rfind('.');
  const std::string mod_pref =
      dot_pos == std::string::npos ? std::string{} : canonical_name.substr(0, dot_pos);
  const std::string prev_pref = cur_module_prefix_;
  cur_module_prefix_ = mod_pref;

  const std::uint32_t sid = struct_name_to_id_.at(canonical_name);
  mod_.structs[sid].fields.clear();
  mod_.structs[sid].methods.clear();

  std::vector<HirStructField> fields;
  fields.reserve(decl->fields.size());
  for (const auto& f : decl->fields) {
    fields.push_back(HirStructField{
        .name = std::string(f.name),
        .type = resolve_type(f.type, type_env, canonical_name),
        .is_pub = f.is_pub,
        .span = f.span,
    });
  }
  mod_.structs[sid].fields = std::move(fields);

  auto methods = register_methods(
      canonical_name, mod_pref,
      OutsideMethods(*this).methods_of(qualify_name(mod_pref, decl->name), decl->methods),
      decl->generics, type_env);
  auto& hs = mod_.structs[sid];
  hs.methods = std::move(methods);
  const bool has_drop =
      std::ranges::any_of(decl->methods, [](const ast::FunDecl* m) { return m->name == "drop"; });
  if (has_drop) {
    hs.implements_drop = true;
    hs.drop_fn_name = support::format("{}.drop", canonical_name);
  }
  // Only std containers name a method `relocate` for the compiler.
  if ((canonical_name.starts_with("std.collections.") ||
       canonical_name.starts_with("std.core.Owned") || canonical_name == "std.core.String") &&
      std::ranges::any_of(decl->methods,
                          [](const ast::FunDecl* m) { return m->name == "relocate"; })) {
    hs.relocate_fn_name = support::format("{}.relocate", canonical_name);
  }
  cur_module_prefix_ = prev_pref;
}

std::vector<std::string>
ModuleAnalyzer::register_methods(const std::string& owner, const std::string& mod_pref,
                                 std::span<const ast::FunDecl* const> decls,
                                 std::span<const ast::GenericParam> generics,
                                 const std::map<std::string, TypeId>& type_env) {
  std::vector<std::string> names;
  for (const ast::FunDecl* m : decls) {
    const std::string mname = support::format("{}.{}", owner, m->name);
    names.push_back(mname);
    FnSig sig{
        .name = mname,
        .ast = m,
        .owner_struct = owner,
        .module_prefix = mod_pref,
        // One with bounds of its own is made when it is first called.
        .is_generic = !m->generics.empty() || OutsideMethods(*this).is_bounded(*m),
    };
    auto env = m->owner.empty() ? type_env : OutsideMethods::rename_params(*m, generics, type_env);
    if (!sig.is_generic)
      resolve_fun_signature(sig, env, owner);
    check_called_by_language(sig);
    if (!sig.is_generic || !m->generics.empty())
      OperatorMethods(*this).check_signature(sig);
    fn_sigs_[mname] = std::move(sig);
    method_type_envs_[mname] = std::move(env);

    // The language calls `fmt` and `repr` by itself when a value is printed, so an instance that
    // meets their bounds gets them now.
    if ((m->name == "fmt" || m->name == "repr") && m->generics.empty() &&
        OutsideMethods(*this).is_bounded(*m) &&
        std::ranges::none_of(
            type_env,
            [this](const auto& entry) { return Bounds(*this).mentions_param(entry.second); }) &&
        OutsideMethods(*this).meets_owner_bounds(mname, std::nullopt))
      OutsideMethods(*this).make_bounded_method(mname, m->span);
  }
  return names;
}

void ModuleAnalyzer::queue_method_bodies(const std::string& owner,
                                         const std::vector<std::string>& methods) {
  if (cur_fn_ == nullptr)
    return;
  for (const std::string& mname : methods) {
    const auto& sig = fn_sigs_.at(mname);
    if (!sig.is_generic && sig.ast != nullptr && sig.ast->body != nullptr) {
      pending_mono_funs_.push_back(
          PendingMonoFun{mname, sig.ast, owner, method_type_envs_.at(mname), requested_at_});
    }
  }
}

void ModuleAnalyzer::populate_concrete_enum(const std::string& canonical_name,
                                            const ast::EnumDecl* decl,
                                            const std::map<std::string, TypeId>& type_env) {
  const auto dot_pos = canonical_name.rfind('.');
  const std::string prev_pref = cur_module_prefix_;
  cur_module_prefix_ =
      dot_pos == std::string::npos ? std::string{} : canonical_name.substr(0, dot_pos);
  const std::uint32_t eid = enum_name_to_id_.at(canonical_name);
  mod_.enums[eid].variants.clear();

  std::vector<HirEnumVariant> variants;
  std::uint32_t tag = 0;
  for (const auto& v : decl->variants) {
    HirEnumVariant hv{.name = std::string(v.name), .tag = tag++};
    for (const ast::TypeNode* fty : v.fields)
      hv.payload.push_back(resolve_type(fty, type_env, canonical_name));
    variants.push_back(std::move(hv));
  }
  mod_.enums[eid].variants = std::move(variants);
  const std::string mod_pref = cur_module_prefix_;
  const auto methods = register_methods(
      canonical_name, mod_pref,
      OutsideMethods(*this).methods_of(qualify_name(mod_pref, decl->name), decl->methods),
      decl->generics, type_env);
  for (const ast::FunDecl* m : decl->methods) {
    if (m->name == "drop") {
      diag_.report(Code::S0029, "an enum cannot define its own destructor", m->span,
                   "payloads are destroyed automatically; put the destructor on a payload type");
    }
  }
  queue_method_bodies(canonical_name, methods);
  cur_module_prefix_ = prev_pref;
}

void ModuleAnalyzer::populate_interface(const std::string& name, const ast::InterfaceDecl* decl) {
  const std::uint32_t iid = interface_name_to_id_.at(name);
  std::map<std::string, TypeId> base_env;
  for (const auto& g : decl->generics)
    base_env[std::string(g.name)] = mod_.types.intern_type_param(std::string(g.name));
  // `Self` is a type parameter that each type that fits replaces, so it may stand anywhere, even in
  // `Result![Self, E]` of a function without `self`.
  base_env["Self"] = mod_.types.intern_type_param("Self");
  std::vector<HirInterfaceMethod> methods;
  for (const ast::FunDecl* m : decl->methods) {
    std::map<std::string, TypeId> m_env = base_env;
    const auto outer_bounds = param_bounds_;
    Bounds(*this).declare_params(m->generics, m_env);
    HirInterfaceMethod hm{.name = std::string(m->name)};
    for (const auto& p : m->params) {
      if (p.is_self) {
        hm.is_mut = p.is_mut_self;
        continue;
      }
      TypeId pty = resolve_type(p.type, m_env, name);
      if (p.is_variadic) {
        hm.is_variadic = true;
        if (pty != mod_.types.error_ty())
          pty = mod_.types.intern_slice(pty, false);
      }
      hm.params.push_back(pty);
    }
    hm.ret = m->ret_type != nullptr ? resolve_type(m->ret_type, m_env, name) : mod_.types.void_ty();
    param_bounds_ = outer_bounds;
    methods.push_back(std::move(hm));
  }
  mod_.interfaces[iid].methods = std::move(methods);
}

void ModuleAnalyzer::resolve_fun_signature(FnSig& sig,
                                           const std::map<std::string, TypeId>& type_env,
                                           const std::string& self_struct) {
  sig.param_types.clear();
  for (const auto& p : sig.ast->params) {
    if (p.is_self) {
      TypeId self_ty = mod_.types.error_ty();
      if (const auto st = struct_name_to_type_.find(self_struct); st != struct_name_to_type_.end())
        self_ty = st->second;
      else if (const auto en = enum_name_to_type_.find(self_struct); en != enum_name_to_type_.end())
        self_ty = en->second;
      if (p.is_ptr_self)
        self_ty = mod_.types.intern_pointer(self_ty, p.is_mut_self);
      sig.param_types.push_back(self_ty);
    } else {
      TypeId pty = resolve_type(p.type, type_env, self_struct);
      if (p.is_variadic && pty != mod_.types.error_ty())
        pty = mod_.types.intern_slice(pty, false);
      sig.param_types.push_back(pty);
    }
  }
  sig.ret_type = sig.ast->ret_type != nullptr
                     ? resolve_type(sig.ast->ret_type, type_env, self_struct)
                     : mod_.types.void_ty();
}

} // namespace slang::sema
