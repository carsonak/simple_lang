/// @file
/// @brief Implementation of the resource-ownership queries over typed HIR.

#include "slang/hir/drop_info.hpp"

#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <algorithm>
#include <type_traits>
#include <unordered_set>
#include <variant>
#include <vector>

namespace slang::hir {

namespace {

/// @brief Adds the types that a value of a type holds by value.
/// @param mod Module that owns the types.
/// @param id Type to take apart.
/// @param parts Receives them.
void add_parts(const HirModule& mod, TypeId id, std::vector<TypeId>& parts) {
  std::visit(
      [&](const auto& k) {
        using T = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<T, StructType>) {
          for (const HirStructField& field : mod.structs[k.struct_id].fields)
            parts.push_back(field.type);
        } else if constexpr (std::is_same_v<T, EnumType>) {
          for (const HirEnumVariant& variant : mod.enums[k.enum_id].variants)
            parts.insert(parts.end(), variant.payload.begin(), variant.payload.end());
        } else if constexpr (std::is_same_v<T, TupleType>) {
          parts.insert(parts.end(), k.elems.begin(), k.elems.end());
        } else if constexpr (std::is_same_v<T, UnionType>) {
          parts.insert(parts.end(), k.members.begin(), k.members.end());
        } else if constexpr (std::is_same_v<T, ArrayType>) {
          parts.push_back(k.elem);
        }
      },
      mod.types.get(id).kind);
}

/// @brief Tells whether a type, or a part that it holds by value, fits.
///
/// Looks at each type once, so the time does not depend on how often a part occurs, and a type that
/// contains itself, which sema rejects (`S0021`) but may still hand to later passes, is no trap.
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @param fits Asked for each type. It may add types to look at to its second argument.
/// @return `true` when one fits.
template <class Fits> bool any_part(const HirModule& mod, TypeId id, const Fits& fits) {
  std::unordered_set<TypeId> seen;
  std::vector<TypeId> open{id};
  while (!open.empty()) {
    const TypeId next = open.back();
    open.pop_back();
    if (next == kInvalidTypeId || !seen.insert(next).second)
      continue;
    if (fits(next, open))
      return true;
    add_parts(mod, next, open);
  }
  return false;
}

} // namespace

std::vector<TypeId> parts_by_value(const HirModule& mod, TypeId id) {
  std::vector<TypeId> parts;
  (void)any_part(mod, id, [&](TypeId part, auto&) {
    parts.push_back(part);
    return false;
  });
  return parts;
}

bool type_holds_mut(const HirModule& mod, TypeId id) {
  return any_part(mod, id, [&](TypeId part, auto&) {
    const auto& kind = mod.types.get(part).kind;
    const auto* pointer = std::get_if<PointerType>(&kind);
    const auto* slice = std::get_if<SliceType>(&kind);
    return (pointer != nullptr && pointer->is_mut) || (slice != nullptr && slice->is_mut);
  });
}

bool type_holds_reference(const HirModule& mod, TypeId id) {
  return any_part(mod, id, [&](TypeId part, std::vector<TypeId>& open) {
    return std::visit(
        [&](const auto& k) {
          using T = std::decay_t<decltype(k)>;
          // A container keeps its elements where the types of its fields do not show them.
          if constexpr (std::is_same_v<T, StructType>) {
            const auto& args = mod.structs[k.struct_id].type_args;
            // An `Owned![Shape]` is only made from what holds none.
            const bool owns_object = !args.empty() && std::holds_alternative<InterfaceType>(
                                                          mod.types.get(args.front()).kind);
            if (!owns_object)
              open.insert(open.end(), args.begin(), args.end());
          } else if constexpr (std::is_same_v<T, EnumType>) {
            const auto& args = mod.enums[k.enum_id].type_args;
            open.insert(open.end(), args.begin(), args.end());
          }
          return std::is_same_v<T, PointerType> || std::is_same_v<T, SliceType> ||
                 std::is_same_v<T, StrType> || std::is_same_v<T, FunctionType> ||
                 std::is_same_v<T, TaskType> || std::is_same_v<T, AnyType> ||
                 std::is_same_v<T, InterfaceType> || std::is_same_v<T, TypeParamType>;
        },
        mod.types.get(part).kind);
  });
}

bool type_leads_to_places(const HirModule& mod, TypeId id) {
  return any_part(mod, id, [&](TypeId part, std::vector<TypeId>& open) {
    return std::visit(
        [&](const auto& k) {
          using T = std::decay_t<decltype(k)>;
          if constexpr (std::is_same_v<T, PointerType>) {
            open.push_back(k.pointee);
            return k.is_mut;
          } else if constexpr (std::is_same_v<T, SliceType>) {
            open.push_back(k.elem);
            return k.is_mut;
          } else if constexpr (std::is_same_v<T, StructType>) {
            // What a container or a counted owner holds shows only in its type arguments.
            const HirStruct& type = mod.structs[k.struct_id];
            open.insert(open.end(), type.type_args.begin(), type.type_args.end());
            return type.is_cell;
          } else {
            return std::is_same_v<T, FunctionType> || std::is_same_v<T, AnyType> ||
                   std::is_same_v<T, InterfaceType>;
          }
        },
        mod.types.get(part).kind);
  });
}

bool type_needs_relocate(const HirModule& mod, TypeId id) {
  return any_part(mod, id, [&](TypeId part, auto&) {
    const auto* st = std::get_if<StructType>(&mod.types.get(part).kind);
    return st != nullptr && !mod.structs[st->struct_id].relocate_fn_name.empty();
  });
}

bool type_lends_owners(const HirModule& mod, TypeId id) {
  return any_part(mod, id, [&](TypeId part, std::vector<TypeId>& open) {
    const auto& kind = mod.types.get(part).kind;
    const auto* pointer = std::get_if<PointerType>(&kind);
    const auto* slice = std::get_if<SliceType>(&kind);
    TypeId target = kInvalidTypeId;
    if (pointer != nullptr && pointer->is_mut)
      target = pointer->pointee;
    else if (slice != nullptr && slice->is_mut)
      target = slice->elem;
    if (target == kInvalidTypeId)
      return false;
    open.push_back(target);
    return type_needs_relocate(mod, target) ||
           std::holds_alternative<InterfaceType>(mod.types.get(target).kind);
  });
}

std::string_view handle_drop_fn(const TypeTable& types, TypeId id) {
  return std::visit(
      [](const auto& k) -> std::string_view {
        using T = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<T, RegionType>)
          return "slang_rt_region_drop";
        else if constexpr (std::is_same_v<T, TaskType>)
          return "slang_rt_task_drop";
        else if constexpr (std::is_same_v<T, ChanType>)
          return "slang_rt_chan_drop";
        else if constexpr (std::is_same_v<T, BigIntType>)
          return "slang_rt_bigint_drop";
        else if constexpr (std::is_same_v<T, BigRatType>)
          return "slang_rt_bigrat_drop";
        else if constexpr (std::is_same_v<T, BigFloatType>)
          return "slang_rt_bigfloat_drop";
        else if constexpr (std::is_same_v<T, FunctionType>)
          return "slang_rt_shared_drop";
        else if constexpr (std::is_same_v<T, AnyType>)
          return "slang_rt_any_drop";
        else
          return {};
      },
      types.get(id).kind);
}

std::string_view handle_clone_fn(const TypeTable& types, TypeId id) {
  return std::visit(
      [](const auto& k) -> std::string_view {
        using T = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<T, ChanType>)
          return "slang_rt_chan_retain";
        else if constexpr (std::is_same_v<T, BigIntType>)
          return "slang_rt_bigint_clone";
        else if constexpr (std::is_same_v<T, BigRatType>)
          return "slang_rt_bigrat_clone";
        else if constexpr (std::is_same_v<T, BigFloatType>)
          return "slang_rt_bigfloat_clone";
        else if constexpr (std::is_same_v<T, FunctionType>)
          return "slang_rt_shared_retain";
        else if constexpr (std::is_same_v<T, AnyType>)
          return "slang_rt_any_retain";
        else
          return {};
      },
      types.get(id).kind);
}

bool type_needs_drop(const HirModule& mod, TypeId id) {
  return any_part(mod, id, [&](TypeId part, auto&) {
    const auto* st = std::get_if<StructType>(&mod.types.get(part).kind);
    return !handle_drop_fn(mod.types, part).empty() || mod.owned_params.contains(part) ||
           (st != nullptr && mod.structs[st->struct_id].implements_drop);
  });
}

bool dropping_may_wait(const HirModule& mod, TypeId id, const FunctionMayWait& may_wait) {
  return any_part(mod, id, [&](TypeId part, auto&) {
    const auto& kind = mod.types.get(part).kind;
    const auto* st = std::get_if<StructType>(&kind);
    return std::holds_alternative<TaskType>(kind) ||
           (st != nullptr && !mod.structs[st->struct_id].drop_fn_name.empty() &&
            may_wait(mod.structs[st->struct_id].drop_fn_name));
  });
}

std::string drop_fn_name(const HirModule& mod, TypeId id) {
  if (const auto fn = handle_drop_fn(mod.types, id); !fn.empty())
    return std::string(fn);
  if (const auto* st = std::get_if<StructType>(&mod.types.get(id).kind)) {
    const auto& hs = mod.structs[st->struct_id];
    if (hs.implements_drop)
      return hs.drop_fn_name;
  }
  return "drop_glue";
}

bool is_borrowed_value(const HirExpr& expr) {
  if (const auto* lref = std::get_if<HirLocalRef>(&expr.kind))
    return !lref->is_move;
  return std::holds_alternative<HirField>(expr.kind) ||
         std::holds_alternative<HirIndex>(expr.kind) || std::holds_alternative<HirDeref>(expr.kind);
}

} // namespace slang::hir
