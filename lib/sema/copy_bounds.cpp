/// @file
/// @brief The bounds that the compiler decides itself: `Copy` and `Dup`.

#include "bounds.hpp"
#include "calls.hpp"
#include "generics.hpp"
#include "module_analyzer.hpp"
#include "outside_methods.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

namespace {

/// @brief Recursive worker checking whether @p id is or contains a type excluded from `Copy`
///        (`RawPtr`, `@[cell]`, or non-concrete types).
/// @param mod Module owning the types.
/// @param id Type to inspect.
/// @param path Active cycle-detection stack.
/// @return `true` if @p id cannot be `Copy`.
bool holds_non_copy_part(const HirModule& mod, TypeId id, std::vector<TypeId>& path) {
  if (id == kInvalidTypeId || std::ranges::find(path, id) != path.end())
    return false;
  path.push_back(id);
  const auto any_of = [&](const std::vector<TypeId>& ids) {
    return std::ranges::any_of(ids, [&](TypeId t) { return holds_non_copy_part(mod, t, path); });
  };
  const bool result = std::visit(
      [&](const auto& k) -> bool {
        using T = std::decay_t<decltype(k)>;
        if constexpr (std::is_same_v<T, RawPtrType> || std::is_same_v<T, InterfaceType> ||
                      std::is_same_v<T, LengthType> || std::is_same_v<T, ErrorType> ||
                      std::is_same_v<T, UntypedIntType> || std::is_same_v<T, UntypedFloatType>) {
          return true;
        } else if constexpr (std::is_same_v<T, StructType>) {
          const auto& hs = mod.structs[k.struct_id];
          return hs.is_cell || std::ranges::any_of(hs.fields, [&](const auto& f) {
                   return holds_non_copy_part(mod, f.type, path);
                 });
        } else if constexpr (std::is_same_v<T, EnumType>) {
          return std::ranges::any_of(mod.enums[k.enum_id].variants,
                                     [&](const auto& v) { return any_of(v.payload); });
        } else if constexpr (std::is_same_v<T, TupleType>) {
          return any_of(k.elems);
        } else if constexpr (std::is_same_v<T, ArrayType>) {
          return holds_non_copy_part(mod, k.elem, path);
        } else if constexpr (std::is_same_v<T, UnionType>) {
          return any_of(k.members);
        } else {
          return false;
        }
      },
      mod.types.get(id).kind);
  path.pop_back();
  return result;
}

} // namespace

bool Bounds::is_copy_type(TypeId type) const {
  std::vector<TypeId> path;
  return !type_needs_drop(a_.mod_, type) && !type_holds_mut(a_.mod_, type) &&
         !holds_non_copy_part(a_.mod_, type, path);
}

bool Bounds::is_dup_interface(TypeId iface) const {
  const auto* it = std::get_if<InterfaceType>(&a_.mod_.types.get(iface).kind);
  return it != nullptr && a_.mod_.interfaces[it->iface_id].name == "std.core.Dup";
}

std::vector<std::string> Bounds::dup_problems(TypeId concrete, const Bound& bound) {
  if (concrete == a_.mod_.types.error_ty())
    return {};
  const auto entry = a_.deciding_.emplace(concrete, kDupDecidingTag);
  if (!entry.second)
    return {};

  struct Guard {
    ModuleAnalyzer& a;
    decltype(a_.deciding_)::iterator it;

    Guard(ModuleAnalyzer& analyzer, decltype(a_.deciding_)::iterator entry)
        : a(analyzer), it(entry) {}

    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

    ~Guard() {
      a.deciding_.erase(it);
    }
  } const guard(a_, entry.first);

  const TypeTable& types = a_.mod_.types;
  if (!handle_clone_fn(types, concrete).empty())
    return {};

  const auto& kind = types.get(concrete).kind;
  if (const auto* st = std::get_if<StructType>(&kind)) {
    const HirStruct& hs = a_.mod_.structs[st->struct_id];
    if (hs.no_dup)
      return {"marked '@[no_dup]'"};
    if (hs.is_cell)
      return {"marked '@[cell]'"};
    if (hs.implements_drop)
      return {"defines 'drop', so it needs a 'fits core.Dup' block"};
    for (const HirStructField& f : hs.fields) {
      if (!check_bound(f.type, bound, std::nullopt))
        return {support::format("field '{}' of type '{}' does not fit 'Dup'", f.name,
                                types.to_string(f.type))};
    }
    return {};
  }
  if (const auto* et = std::get_if<EnumType>(&kind)) {
    const HirEnum& he = a_.mod_.enums[et->enum_id];
    if (he.no_dup)
      return {"marked '@[no_dup]'"};
    for (const HirEnumVariant& v : he.variants) {
      for (const TypeId p : v.payload) {
        if (!check_bound(p, bound, std::nullopt))
          return {support::format("variant '{}' holds '{}', which does not fit 'Dup'", v.name,
                                  types.to_string(p))};
      }
    }
    return {};
  }
  if (is_copy_type(concrete))
    return {};
  if (const auto* tt = std::get_if<TupleType>(&kind)) {
    for (const TypeId elem : tt->elems) {
      if (!check_bound(elem, bound, std::nullopt))
        return {support::format("element '{}' does not fit 'Dup'", types.to_string(elem))};
    }
    return {};
  }
  if (const auto* at = std::get_if<ArrayType>(&kind)) {
    if (!check_bound(at->elem, bound, std::nullopt))
      return {support::format("element '{}' does not fit 'Dup'", types.to_string(at->elem))};
    return {};
  }
  if (const auto* ut = std::get_if<UnionType>(&kind)) {
    for (const TypeId member : ut->members) {
      if (!check_bound(member, bound, std::nullopt))
        return {support::format("member '{}' does not fit 'Dup'", types.to_string(member))};
    }
    return {};
  }
  return {support::format("type '{}' does not fit 'Dup'", types.to_string(concrete))};
}

} // namespace slang::sema
