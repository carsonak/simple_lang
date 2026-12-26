/// @file
/// @brief Bounds on type parameters: what they name, and whether a type fits.

#include "bounds.hpp"

#include "calls.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "operator_methods.hpp"
#include "outside_methods.hpp"
#include "syntax_queries.hpp"
#include "zero_needs.hpp"
#include "zero_values.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/diag/codes.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

std::optional<Bound> Bounds::resolve_bound(const ast::TypeNode* node,
                                           const std::map<std::string, TypeId>& env) {
  const auto* named = std::get_if<ast::NamedType>(&node->kind);
  if (named != nullptr && named->path.size() == 1) {
    const auto built_in = builtin_bound(named->path[0]);
    if (built_in && !a_.interface_decls_.contains(a_.resolve_local_or_qualified(named->path[0])))
      return Bound{.kind = *built_in};
  }
  a_.interface_use_ = InterfaceUse::Bound;
  const TypeId type = a_.resolve_type(node, env, {});
  if (type == a_.mod_.types.error_ty())
    return std::nullopt;
  if (type == a_.mod_.types.usize_ty())
    return Bound{.kind = Bound::Length};
  const auto* iface = std::get_if<InterfaceType>(&a_.mod_.types.get(type).kind);
  if (iface == nullptr) {
    a_.report_once(
        Code::S0008, support::format("'{}' is not an interface", a_.mod_.types.to_string(type)),
        node->span,
        a_.mod_.types.is_fixed_int(type) ? "only 'usize' can stand here, for an array length" : "");
    return std::nullopt;
  }
  if (iface->name.starts_with("std.core.")) {
    if (const auto built_in = builtin_bound(iface->name))
      return Bound{.kind = *built_in};
  }
  return Bound{.kind = Bound::Interface,
               .iface = a_.interface_name_to_type_.at(iface->name),
               .args = iface->args};
}

bool Bounds::mentions_param(TypeId type) const {
  if (type == kInvalidTypeId)
    return false;
  if (const auto origin = a_.generic_origins_.find(type); origin != a_.generic_origins_.end()) {
    return std::ranges::any_of(origin->second.args, [this](TypeId a) { return mentions_param(a); });
  }
  const auto& kind = a_.mod_.types.get(type).kind;
  if (std::holds_alternative<TypeParamType>(kind))
    return true;
  if (const auto* p = std::get_if<PointerType>(&kind))
    return mentions_param(p->pointee);
  if (const auto* sl = std::get_if<SliceType>(&kind))
    return mentions_param(sl->elem);
  if (const auto* a = std::get_if<ArrayType>(&kind))
    return a->length_param != kInvalidTypeId || mentions_param(a->elem);
  if (const auto* sv = std::get_if<SimdType>(&kind))
    return sv->lanes_param != kInvalidTypeId || mentions_param(sv->elem);
  const auto mentions = [this](TypeId e) {
    return mentions_param(e);
  };
  if (const auto* i = std::get_if<InterfaceType>(&kind))
    return std::ranges::any_of(i->args, mentions);
  if (const auto* t = std::get_if<TupleType>(&kind))
    return std::ranges::any_of(t->elems, mentions);
  if (const auto* task = std::get_if<TaskType>(&kind))
    return mentions_param(task->result);
  if (const auto* chan = std::get_if<ChanType>(&kind))
    return mentions_param(chan->elem);
  if (const auto* fn = std::get_if<FunctionType>(&kind))
    return mentions_param(fn->ret) || std::ranges::any_of(fn->params, mentions);
  if (const auto* u = std::get_if<UnionType>(&kind))
    return std::ranges::any_of(u->members, mentions);
  return false;
}

TypeId Bounds::substitute(TypeId type, TypeId self, TypeId iface,
                          const std::map<TypeId, TypeId>& env) {
  if (type == iface || type == a_.mod_.types.intern_type_param("Self"))
    return self;
  if (const auto it = env.find(type); it != env.end())
    return it->second;
  const auto sub = [&](TypeId t) {
    return substitute(t, self, iface, env);
  };
  if (const auto origin = a_.generic_origins_.find(type); origin != a_.generic_origins_.end()) {
    const std::string base = origin->second.base;
    std::vector<TypeId> args = origin->second.args;
    for (TypeId& a : args)
      a = sub(a);
    if (args == a_.generic_origins_.at(type).args)
      return type;
    if (const auto en = a_.enum_decls_.find(base); en != a_.enum_decls_.end())
      return Generics(a_).instantiate_generic_enum(base, en->second, args, en->second->span);
    return Generics(a_).instantiate_generic_struct(base, a_.struct_decls_.at(base), args,
                                                   a_.struct_decls_.at(base)->span);
  }

  // Copied, since interning can move the storage.
  const auto kind = a_.mod_.types.get(type).kind;
  if (const auto* p = std::get_if<PointerType>(&kind))
    return a_.mod_.types.intern_pointer(sub(p->pointee), p->is_mut);
  if (const auto* sl = std::get_if<SliceType>(&kind))
    return a_.mod_.types.intern_slice(sub(sl->elem), sl->is_mut);
  if (const auto* a = std::get_if<ArrayType>(&kind)) {
    const TypeId elem = sub(a->elem);
    const TypeId length = a->length_param == kInvalidTypeId ? kInvalidTypeId : sub(a->length_param);
    const auto* known = length == kInvalidTypeId
                            ? nullptr
                            : std::get_if<LengthType>(&a_.mod_.types.get(length).kind);
    return known != nullptr ? a_.mod_.types.intern_array(elem, known->value)
                            : a_.mod_.types.intern_array(elem, a->length, length);
  }
  if (const auto* sv = std::get_if<SimdType>(&kind)) {
    const TypeId elem = sub(sv->elem);
    const TypeId lanes = sv->lanes_param == kInvalidTypeId ? kInvalidTypeId : sub(sv->lanes_param);
    const auto* known =
        lanes == kInvalidTypeId ? nullptr : std::get_if<LengthType>(&a_.mod_.types.get(lanes).kind);
    return known != nullptr
               ? a_.mod_.types.intern_simd(elem, static_cast<std::uint32_t>(known->value))
               : a_.mod_.types.intern_simd(elem, sv->lanes, lanes);
  }
  if (const auto* i = std::get_if<InterfaceType>(&kind); i != nullptr && !i->args.empty()) {
    std::vector<TypeId> args;
    args.reserve(i->args.size());
    for (const TypeId arg : i->args)
      args.push_back(sub(arg));
    return a_.mod_.types.intern_interface(i->iface_id, i->name, std::move(args));
  }
  if (const auto* t = std::get_if<TupleType>(&kind)) {
    std::vector<TypeId> elems;
    elems.reserve(t->elems.size());
    for (const TypeId e : t->elems)
      elems.push_back(sub(e));
    return a_.mod_.types.intern_tuple(std::move(elems));
  }
  if (const auto* task = std::get_if<TaskType>(&kind))
    return a_.mod_.types.intern_task(sub(task->result));
  if (const auto* chan = std::get_if<ChanType>(&kind))
    return a_.mod_.types.intern_chan(sub(chan->elem));
  if (const auto* fn = std::get_if<FunctionType>(&kind)) {
    FunctionType out = *fn;
    for (TypeId& p : out.params)
      p = sub(p);
    out.ret = sub(out.ret);
    return a_.mod_.types.intern_function(std::move(out));
  }
  if (const auto* u = std::get_if<UnionType>(&kind)) {
    std::vector<TypeId> members;
    members.reserve(u->members.size());
    for (const TypeId m : u->members)
      members.push_back(sub(m));
    return a_.mod_.types.intern_union(members);
  }
  return type;
}

bool Bounds::check_bound(TypeId type, const Bound& bound, std::optional<source::SourceSpan> span) {
  if (type == a_.mod_.types.error_ty())
    return true;
  const TypeTable& types = a_.mod_.types;

  // `*mut T` stands in for `T` where methods are asked for.
  if (const auto* ptr = std::get_if<PointerType>(&types.get(type).kind);
      ptr != nullptr && ptr->is_mut && bound.kind == Bound::Interface &&
      a_.is_type_param(ptr->pointee))
    type = ptr->pointee;
  const auto& kind = types.get(type).kind;
  std::string name;
  std::string detail;
  bool ok = false;
  switch (bound.kind) {
  case Bound::Numeric:
    name = "Numeric";
    ok = types.is_numeric(type);
    break;
  case Bound::Ord:
    name = "Ord";
    ok = OperatorMethods(a_).is_ordered(type);
    detail = OperatorMethods(a_).hint(ast::BinaryOp::Lt, type);
    break;
  case Bound::Eq:
    name = "Eq";
    ok = OperatorMethods(a_).is_equatable(type);
    detail = OperatorMethods(a_).hint(ast::BinaryOp::Eq, type);
    break;
  case Bound::Hash:
    name = "Hash";
    ok = OperatorMethods(a_).is_hashable(type);
    detail = OperatorMethods(a_).hash_hint(type);
    break;
  case Bound::Copy:
    name = "Copy";
    ok = is_copy_type(type);
    detail = "a value with a destructor, a '*mut', a 'RawPtr', or a "
             "'@[cell]' cannot be copied implicitly";
    break;
  case Bound::Word: {
    name = "Word";
    std::uint32_t bits = 0;
    if (const auto* i = std::get_if<SignedIntType>(&kind))
      bits = i->bits;
    else if (const auto* u = std::get_if<UnsignedIntType>(&kind))
      bits = u->bits;
    ok = bits == 8 || bits == 16 || bits == 32 || bits == 64 || type == types.bool_ty() ||
         type == types.char_ty();
    detail = "a processor changes integers of 8, 16, 32, and 64 bits, "
             "'bool', and 'char' in one step; use a 'Mutex' for others";
    break;
  }
  case Bound::Zero:
    name = "Zero";
    detail = ZeroValues(a_).missing_zero(type);
    ok = detail.empty();
    break;
  case Bound::Length:
    name = "usize";
    ok = std::holds_alternative<LengthType>(kind);
    detail = "an array length is expected here: a number, a constant, or a "
             "parameter declared with ': usize'";
    break;
  case Bound::Interface:
    name = types.to_string(bound.iface);
    if (!a_.is_type_param(type)) {
      const auto problems = interface_problems(type, bound);
      ok = problems.empty();
      for (const std::string& p : problems)
        detail += (detail.empty() ? "" : "; ") + p;
    }
    break;
  }
  if (a_.is_type_param(type)) {
    const auto it = a_.param_bounds_.find(type);
    bool has_iface =
        it != a_.param_bounds_.end() && std::ranges::any_of(it->second, [&](const Bound& b) {
          return b.iface == bound.iface && b.args == bound.args;
        });
    if (!has_iface && bound.kind == Bound::Interface && is_dup_interface(bound.iface)) {
      has_iface = a_.has_bound(type, Bound::Copy);
    }
    ok = bound.kind != Bound::Interface ? a_.has_bound(type, bound.kind) : has_iface;
    // A body needs no written `Zero`: what it passes on becomes a need of its own.
    ok |= bound.kind == Bound::Zero && span && ZeroNeedCheck(a_).is_noting();
    detail = support::format("declare '{}: {}'", types.to_string(type), name);
  }
  if (ok && span && bound.kind == Bound::Zero)
    ZeroNeedCheck(a_).note_value(type, *span);
  if (!ok && span) {
    a_.report_once(
        Code::S0008,
        support::format("type '{}' does not satisfy '{}'", a_.mod_.types.to_string(type), name),
        *span, std::move(detail));
  }
  return ok;
}

} // namespace slang::sema
