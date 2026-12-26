/// @file
/// @brief Instances of generic types and functions, and inference of their arguments.

#include "generics.hpp"

#include "bounds.hpp"
#include "constants.hpp"
#include "interface_values.hpp"
#include "lengths.hpp"
#include "module_analyzer.hpp"
#include "outside_methods.hpp"
#include "syntax_queries.hpp"
#include "zero_needs.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// @brief Tells whether an argument is `[]`, which has no type of its own.
/// @param arg Argument of a call.
/// @return `true` for a list without elements.
bool is_empty_list(const ast::Expr& arg) {
  const auto* list = std::get_if<ast::ArrayLitExpr>(&arg.kind);
  return list != nullptr && list->elements.empty();
}

/// @brief Returns the parameter that stands for the length of an array.
/// @param array Type of a parameter, as written.
/// @param names Type parameters to look for.
/// @return Its name, or nothing when the length is something else.
std::string_view length_name(const ast::ArrayType& array, const std::set<std::string_view>& names) {
  const auto* name = std::get_if<ast::IdentExpr>(&array.length->kind);
  return name != nullptr && names.contains(name->name) ? name->name : std::string_view{};
}

} // namespace

TypeId Generics::instantiate_generic_struct(const std::string& base_name,
                                            const ast::StructDecl* decl,
                                            std::span<const ast::TypeNode*> ast_args,
                                            const std::map<std::string, TypeId>& type_env,
                                            const std::string& self_struct,
                                            source::SourceSpan span) {
  if (ast_args.size() != decl->generics.size()) {
    a_.diag_.report(Code::S0009,
                    support::format("struct '{}' expects {} generic arguments, got {}", base_name,
                                    decl->generics.size(), ast_args.size()),
                    span);
    return a_.mod_.types.error_ty();
  }
  std::vector<TypeId> args;
  for (const ast::TypeNode* a : ast_args) {
    if (base_name == "std.core.Owned")
      a_.interface_use_ = InterfaceUse::Value;
    args.push_back(Lengths(a_).argument(a, type_env, self_struct));
  }
  if (base_name == "std.core.Owned" && InterfaceValues(a_).is_interface(args[0])) {
    const std::string owner = "std.core.OwnedObject";
    return instantiate_generic_struct(owner, a_.struct_decls_.at(owner), args, span);
  }
  return instantiate_generic_struct(base_name, decl, args, span);
}

TypeId Generics::instantiate_generic_struct(const std::string& base_name,
                                            const ast::StructDecl* decl,
                                            const std::vector<TypeId>& args,
                                            source::SourceSpan span) {
  const bool owns_object = base_name == "std.core.OwnedObject";
  if (std::ranges::contains(args, a_.mod_.types.error_ty()) ||
      (!owns_object &&
       !Bounds(a_).check_generic_bounds(decl->generics, args, module_prefix_of(base_name), span)))
    return a_.mod_.types.error_ty();

  const std::string mangled = a_.mod_.types.mangle(base_name, args);
  if (a_.struct_name_to_type_.contains(mangled))
    return a_.struct_name_to_type_.at(mangled);
  if (is_endless(base_name, args, span))
    return a_.mod_.types.error_ty();

  const auto sid = static_cast<std::uint32_t>(a_.mod_.structs.size());
  a_.mod_.structs.push_back(HirStruct{
      .id = sid,
      .name = mangled,
      .is_pub = decl->is_pub,
      .is_packed = decl->is_packed,
      .keeps_order = has_mark(decl->attrs, "layout"),
      .is_cell = has_mark(decl->attrs, "cell"),
      .derives_order = has_mark(decl->attrs, "derive"),
      .no_dup = has_mark(decl->attrs, "no_dup"),
      .coroutines = coroutine_use(*decl),
  });
  a_.struct_name_to_id_[mangled] = sid;
  // Programs only know `Owned`.
  const TypeId tid =
      a_.mod_.types.intern_struct(sid, mangled, {owns_object ? "std.core.Owned" : base_name, args});
  a_.struct_name_to_type_[mangled] = tid;
  a_.generic_origins_[tid] = GenericOrigin{base_name, args};
  a_.mod_.structs[sid].type_args = args;

  std::map<std::string, TypeId> sub_env;
  for (std::size_t i = 0; i < decl->generics.size(); ++i)
    sub_env[std::string(decl->generics[i].name)] = args[i];
  a_.instance_depths_[tid] = 1 + nesting_of(args);
  a_.populate_concrete_struct(mangled, decl, sub_env);
  a_.queue_method_bodies(mangled, std::vector(a_.mod_.structs[sid].methods));
  return tid;
}

TypeId Generics::instantiate_generic_enum(const std::string& base_name, const ast::EnumDecl* decl,
                                          std::span<const ast::TypeNode*> ast_args,
                                          const std::map<std::string, TypeId>& type_env,
                                          const std::string& self_struct, source::SourceSpan span) {
  if (ast_args.size() != decl->generics.size()) {
    a_.diag_.report(Code::S0009,
                    support::format("enum '{}' expects {} generic arguments, got {}", base_name,
                                    decl->generics.size(), ast_args.size()),
                    span);
    return a_.mod_.types.error_ty();
  }
  std::vector<TypeId> args;
  for (const ast::TypeNode* a : ast_args)
    args.push_back(Lengths(a_).argument(a, type_env, self_struct));
  return instantiate_generic_enum(base_name, decl, args, span);
}

TypeId Generics::instantiate_generic_enum(const std::string& base_name, const ast::EnumDecl* decl,
                                          const std::vector<TypeId>& args,
                                          source::SourceSpan span) {
  if (std::ranges::contains(args, a_.mod_.types.error_ty()) ||
      !Bounds(a_).check_generic_bounds(decl->generics, args, module_prefix_of(base_name), span))
    return a_.mod_.types.error_ty();

  const std::string mangled = a_.mod_.types.mangle(base_name, args);
  if (a_.enum_name_to_type_.contains(mangled))
    return a_.enum_name_to_type_.at(mangled);
  if (is_endless(base_name, args, span))
    return a_.mod_.types.error_ty();

  const auto eid = static_cast<std::uint32_t>(a_.mod_.enums.size());
  a_.mod_.enums.push_back(HirEnum{.id = eid,
                                  .name = mangled,
                                  .is_pub = decl->is_pub,
                                  .derives_order = has_mark(decl->attrs, "derive"),
                                  .no_dup = has_mark(decl->attrs, "no_dup")});
  a_.enum_name_to_id_[mangled] = eid;
  const TypeId tid = a_.mod_.types.intern_enum(eid, mangled, {base_name, args});
  a_.enum_name_to_type_[mangled] = tid;
  a_.generic_origins_[tid] = GenericOrigin{base_name, args};
  a_.mod_.enums[eid].type_args = args;

  std::map<std::string, TypeId> sub_env;
  for (std::size_t i = 0; i < decl->generics.size(); ++i)
    sub_env[std::string(decl->generics[i].name)] = args[i];
  a_.instance_depths_[tid] = 1 + nesting_of(args);
  a_.populate_concrete_enum(mangled, decl, sub_env);
  return tid;
}

std::uint32_t Generics::nesting_of(std::span<const TypeId> types) const {
  std::uint32_t deepest = 0;
  for (const TypeId type : types) {
    if (const auto known = a_.instance_depths_.find(type); known != a_.instance_depths_.end()) {
      deepest = std::max(deepest, known->second);
      continue;
    }
    const std::uint32_t inside = std::visit(
        [this](const auto& k) -> std::uint32_t {
          using T = std::decay_t<decltype(k)>;
          if constexpr (std::is_same_v<T, PointerType>)
            return 1 + nesting_of(std::array{k.pointee});
          else if constexpr (std::is_same_v<T, SliceType> || std::is_same_v<T, ArrayType> ||
                             std::is_same_v<T, ChanType>)
            return 1 + nesting_of(std::array{k.elem});
          else if constexpr (std::is_same_v<T, TaskType>)
            return 1 + nesting_of(std::array{k.result});
          else if constexpr (std::is_same_v<T, TupleType>)
            return 1 + nesting_of(k.elems);
          else if constexpr (std::is_same_v<T, UnionType>)
            return 1 + nesting_of(k.members);
          else
            return 0;
        },
        a_.mod_.types.get(type).kind);
    deepest = std::max(deepest, inside);
  }
  return deepest;
}

bool Generics::is_endless(const std::string& name, std::span<const TypeId> args,
                          source::SourceSpan span) {
  if (nesting_of(args) < kMaxInstanceNesting)
    return false;
  // Once: every type on the way there would say the same.
  if (!std::exchange(a_.has_endless_instances_, true))
    a_.report_once(Code::S0021,
                   support::format("the type arguments of '{}' are nested over {} deep here, so "
                                   "some instance probably needs another one without end",
                                   name, kMaxInstanceNesting),
                   span, "use the same type arguments where a type or function uses itself");
  return true;
}

std::string Generics::instantiate_generic_fun(const std::string& base_name,
                                              const std::vector<TypeId>& gargs,
                                              source::SourceSpan span) {
  if (std::ranges::contains(gargs, a_.mod_.types.error_ty()))
    return {};
  const auto& tmpl = a_.fn_sigs_.at(base_name);
  if (tmpl.ast->generics.empty())
    return OutsideMethods(a_).make_bounded_method(base_name, span);
  if (gargs.size() != tmpl.ast->generics.size()) {
    a_.diag_.report(Code::S0009,
                    support::format("function '{}' expects {} generic arguments, got {}", base_name,
                                    tmpl.ast->generics.size(), gargs.size()),
                    span);
    return base_name;
  }
  // Methods of generic structs also see the struct's own type arguments (and `Self`).
  std::map<std::string, TypeId> sub_env;
  if (auto it = a_.method_type_envs_.find(base_name); it != a_.method_type_envs_.end()) {
    sub_env = it->second;
  }
  std::map<std::string, TypeId> outer_env = sub_env;
  if (!tmpl.owner_struct.empty()) {
    if (const auto st = a_.struct_name_to_type_.find(tmpl.owner_struct);
        st != a_.struct_name_to_type_.end())
      outer_env["Self"] = st->second;
    else if (const auto en = a_.enum_name_to_type_.find(tmpl.owner_struct);
             en != a_.enum_name_to_type_.end())
      outer_env["Self"] = en->second;
  }
  if (!Bounds(a_).check_generic_bounds(tmpl.ast->generics, gargs, tmpl.module_prefix, span,
                                       outer_env))
    return {};
  for (std::size_t i = 0; i < tmpl.ast->generics.size(); ++i)
    sub_env[std::string(tmpl.ast->generics[i].name)] = gargs[i];
  ZeroNeedCheck needs(a_);
  needs.note_use(ZeroUser{.function = tmpl.ast}, sub_env, span);
  if (!needs.are_met(ZeroUser{.function = tmpl.ast}, sub_env, span))
    return {};

  std::string mangled = a_.mod_.types.mangle(base_name, gargs);
  if (a_.fn_sigs_.contains(mangled))
    return mangled;
  if (is_endless(base_name, gargs, span))
    return {};

  FnSig spec{
      .name = mangled,
      .ast = tmpl.ast,
      .owner_struct = tmpl.owner_struct,
      .module_prefix = tmpl.module_prefix,
      .is_generic = false,
  };
  {
    const ScopedModulePrefix in_module(a_.cur_module_prefix_, tmpl.module_prefix);
    a_.resolve_fun_signature(spec, sub_env, tmpl.owner_struct);
  }
  a_.fn_sigs_[mangled] = spec;
  a_.method_type_envs_[mangled] = sub_env;
  a_.pending_mono_funs_.push_back(PendingMonoFun{
      mangled, tmpl.ast, tmpl.owner_struct, std::move(sub_env), a_.requested_at_.value_or(span)});
  return mangled;
}

void Generics::unify_generic(const ast::TypeNode* pat, TypeId actual,
                             const std::set<std::string_view>& names,
                             std::map<std::string_view, TypeId>& out) {
  if (pat == nullptr)
    return;
  // Copied, since interning a length can move the storage.
  const auto kind = a_.mod_.types.get(actual).kind;
  if (const auto* nt = std::get_if<ast::NamedType>(&pat->kind)) {
    if (nt->path.size() == 1 && names.contains(nt->path[0])) {
      out.try_emplace(nt->path[0], actual);
      return;
    }
    if (nt->generic_args.empty())
      return;
    if (const auto* task = std::get_if<TaskType>(&kind)) {
      unify_generic(nt->generic_args[0], task->result, names, out);
    } else if (const auto* chan = std::get_if<ChanType>(&kind)) {
      unify_generic(nt->generic_args[0], chan->elem, names, out);
    } else if (const auto* simd = std::get_if<SimdType>(&kind)) {
      const SimdType sv = *simd;
      if (!nt->generic_args.empty())
        unify_generic(nt->generic_args[0], sv.elem, names, out);
      if (nt->generic_args.size() >= 2) {
        if (const auto* lname = std::get_if<ast::NamedType>(&nt->generic_args[1]->kind);
            lname != nullptr && lname->path.size() == 1 && names.contains(lname->path[0])) {
          const TypeId lid = sv.lanes_param != kInvalidTypeId
                                 ? sv.lanes_param
                                 : a_.mod_.types.intern_length(sv.lanes);
          out.try_emplace(lname->path[0], lid);
        }
      }
    } else if (auto it = a_.generic_origins_.find(actual); it != a_.generic_origins_.end()) {
      const auto& args = it->second.args;
      for (std::size_t i = 0; i < args.size() && i < nt->generic_args.size(); ++i)
        unify_generic(nt->generic_args[i], args[i], names, out);
    }
  } else if (const auto* pt = std::get_if<ast::PointerType>(&pat->kind)) {
    if (const auto* ap = std::get_if<PointerType>(&kind))
      unify_generic(pt->pointee, ap->pointee, names, out);
  } else if (const auto* st = std::get_if<ast::SliceType>(&pat->kind)) {
    if (const auto* as = std::get_if<SliceType>(&kind))
      unify_generic(st->elem, as->elem, names, out);
    else if (const auto* aa = std::get_if<ArrayType>(&kind))
      unify_generic(st->elem, aa->elem, names, out);
  } else if (const auto* at = std::get_if<ast::ArrayType>(&pat->kind)) {
    if (const auto* aa = std::get_if<ArrayType>(&kind)) {
      const ArrayType array = *aa; // Interning can move the storage.
      unify_generic(at->elem, array.elem, names, out);
      if (const auto name = length_name(*at, names); !name.empty())
        out.try_emplace(name, Lengths(a_).of(array));
    }
  } else if (const auto* ft = std::get_if<ast::FunType>(&pat->kind)) {
    if (const auto* af = std::get_if<FunctionType>(&kind)) {
      for (std::size_t i = 0; i < ft->params.size() && i < af->params.size(); ++i)
        unify_generic(ft->params[i], af->params[i], names, out);
      unify_generic(ft->ret, af->ret, names, out);
    }
  } else if (const auto* tt = std::get_if<ast::TupleType>(&pat->kind)) {
    if (const auto* ta = std::get_if<TupleType>(&kind)) {
      for (std::size_t i = 0; i < tt->elems.size() && i < ta->elems.size(); ++i)
        unify_generic(tt->elems[i], ta->elems[i], names, out);
    }
  }
}

std::optional<std::vector<TypeId>>
Generics::infer_generic_args(std::span<const ast::GenericParam> generics,
                             std::span<const ast::Param> params, CallSite& site,
                             std::string_view what) {
  std::set<std::string_view> names;
  for (const auto& g : generics)
    names.insert(g.name);
  std::map<std::string_view, TypeId> found;
  std::vector<const ast::Param*> formals;
  for (const auto& p : params) {
    if (!p.is_self)
      formals.push_back(&p);
  }

  site.lowered.resize(site.args.size());
  const auto unwrap_variadic = [this](TypeId actual) -> TypeId {
    const auto& kind = a_.mod_.types.get(actual).kind;
    if (const auto* sl = std::get_if<SliceType>(&kind))
      return sl->elem;
    if (const auto* ar = std::get_if<ArrayType>(&kind))
      return ar->elem;
    return actual;
  };
  const auto all_number_literals = [](const ast::ArrayLitExpr& list) {
    return list.repeat == nullptr && !list.elements.empty() &&
           std::ranges::all_of(list.elements, is_number_literal);
  };
  std::vector<std::size_t> literals;
  for (std::size_t i = 0; i < site.args.size() && i < formals.size(); ++i) {
    if (site.args[i] == nullptr)
      continue;
    if (!mentions_generic(formals[i]->type, names))
      continue;
    if (formals[i]->is_variadic) {
      if (const auto* spread = std::get_if<ast::SpreadExpr>(&site.args[i]->kind)) {
        if (is_empty_list(*spread->value))
          continue;
        if (const auto* list = std::get_if<ast::ArrayLitExpr>(&spread->value->kind);
            list != nullptr && all_number_literals(*list)) {
          literals.push_back(i);
          continue;
        }
        if (site.lowered[i] == nullptr)
          site.lowered[i] = a_.to_plain_pointer(a_.lower_expr(spread->value, kInvalidTypeId));
        unify_generic(formals[i]->type, unwrap_variadic(site.lowered[i]->type), names, found);
        continue;
      }
      if (const auto* list = std::get_if<ast::ArrayLitExpr>(&site.args[i]->kind)) {
        if (list->elements.empty())
          continue;
        if (all_number_literals(*list)) {
          literals.push_back(i);
          continue;
        }
        if (site.lowered[i] == nullptr)
          site.lowered[i] = a_.to_plain_pointer(a_.lower_expr(site.args[i], kInvalidTypeId));
        unify_generic(formals[i]->type, unwrap_variadic(site.lowered[i]->type), names, found);
        continue;
      }
    }
    const auto& ak = site.args[i]->kind;
    if (is_number_literal(site.args[i])) {
      literals.push_back(i);
      continue;
    }
    const auto* list = std::get_if<ast::ArrayLitExpr>(&ak);
    const auto* array = std::get_if<ast::ArrayType>(&formals[i]->type->kind);
    if (list != nullptr && array != nullptr && list->repeat == nullptr &&
        site.lowered[i] == nullptr) {
      // The number of its elements is known before their type.
      if (const auto name = length_name(*array, names); !name.empty())
        found.try_emplace(name, a_.mod_.types.intern_length(list->elements.size()));
      if (!mentions_generic(array->elem, names))
        continue;
    }
    if (is_empty_list(*site.args[i]))
      continue;
    if (site.lowered[i] == nullptr)
      site.lowered[i] = a_.to_plain_pointer(a_.lower_expr(site.args[i], kInvalidTypeId));
    unify_generic(formals[i]->type, site.lowered[i]->type, names, found);
  }
  const auto default_literal_type = [this](const ast::Expr& expr) -> TypeId {
    const auto* negated = std::get_if<ast::UnaryExpr>(&expr.kind);
    const ast::Expr& literal =
        (negated != nullptr && negated->operand != nullptr) ? *negated->operand : expr;
    if (const auto* il = std::get_if<ast::IntLitExpr>(&literal.kind)) {
      const BigInt value = negated != nullptr ? -il->value : il->value;
      return Constants(a_).default_int_type_for_literal(value);
    }
    return a_.mod_.types.f64_ty();
  };
  for (const std::size_t i : literals) {
    const ast::Expr* arg = site.args[i];
    if (arg == nullptr)
      continue;
    if (formals[i]->is_variadic) {
      const ast::Expr* container = arg;
      if (const auto* spread = std::get_if<ast::SpreadExpr>(&container->kind))
        container = spread->value;
      if (container == nullptr)
        continue;
      const auto& list = std::get<ast::ArrayLitExpr>(container->kind);
      if (list.elements.empty() || list.elements.front() == nullptr)
        continue;
      TypeId inferred = default_literal_type(*list.elements.front());
      for (const ast::Expr* elem : list.elements) {
        if (elem != nullptr && default_literal_type(*elem) == a_.mod_.types.f64_ty()) {
          inferred = a_.mod_.types.f64_ty();
          break;
        }
      }
      unify_generic(formals[i]->type, inferred, names, found);
      continue;
    }
    unify_generic(formals[i]->type, default_literal_type(*arg), names, found);
  }

  std::vector<TypeId> out;
  for (const auto& g : generics) {
    const auto it = found.find(g.name);
    if (it == found.end()) {
      // An argument that failed to lower has been reported.
      if (std::ranges::any_of(site.lowered, [this](const auto& a) {
            return a != nullptr && a->type == a_.mod_.types.error_ty();
          }))
        return std::nullopt;
      a_.diag_.report(Code::S0022,
                      support::format("cannot infer type parameter '{}' of '{}'", g.name, what),
                      site.span, support::format("pass it explicitly: `{}![...](...)`", what));
      return std::nullopt;
    }
    // An argument whose type is unknown has been reported.
    if (it->second == a_.mod_.types.error_ty())
      return std::nullopt;
    out.push_back(it->second);
  }
  return out;
}

} // namespace slang::sema
