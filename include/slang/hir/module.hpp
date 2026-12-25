/// @file
/// @brief Typed HIR module container and declaration helpers.

#ifndef SLANG_HIR_MODULE_HPP
#define SLANG_HIR_MODULE_HPP

#include "slang/hir/fwd.hpp"
#include "slang/hir/items.hpp"
#include "slang/hir/types.hpp"

#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace slang::hir {

/// @brief Complete typed HIR output for a compiled module ready for LLVM codegen and `.slmod`
/// export.
struct HirModule {
  std::string name; ///< Canonical module name.
  TypeTable types;  ///< Interned semantic type table.
  // Deques: instances are added while references to others are in use.
  std::deque<HirStruct> structs;        ///< All concrete & monomorphized structs.
  std::deque<HirEnum> enums;            ///< All concrete enums.
  std::vector<HirInterface> interfaces; ///< All structural interfaces.
  /// For each interface that a pattern names on an `Any`: the types put in an `Any` anywhere in the
  /// program that fit it.
  std::map<TypeId, std::vector<TypeId>> any_fits = {};
  std::vector<HirConst> consts;      ///< All compile-time constants.
  std::deque<HirFunction> functions; ///< All concrete & monomorphized functions.
  /// Type parameters whose values count as owned now: `HirFunction::owned_params` of the function
  /// that is being lowered or checked for moves, empty at all other times.
  std::set<TypeId> owned_params = {};
};

/// @brief Tells whether the standard library declares something.
/// @param name Canonical name, such as `std.core.Option`.
/// @return `false` for what a program declares, and for instances of generic functions and types,
///   whose names contain their type arguments.
[[nodiscard]] constexpr bool is_std_declaration(std::string_view name) noexcept {
  return name.starts_with("std.") && !name.contains(kInstanceMark);
}

} // namespace slang::hir

#endif // SLANG_HIR_MODULE_HPP
