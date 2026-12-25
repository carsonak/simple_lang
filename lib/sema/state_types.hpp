/// @file
/// @brief Semantic type tables, generic origins, and interface tracking state.

#ifndef SLANG_LIB_SEMA_STATE_TYPES_HPP
#define SLANG_LIB_SEMA_STATE_TYPES_HPP

#include "analyzer_types.hpp"

#include "slang/hir/module.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

/// @brief HIR module under construction and type/generic/interface lookup tables.
struct TypeState {
  /// The module being built.
  HirModule mod_;
  /// Type parameters in reach of each method, by its canonical name.
  std::map<std::string, std::map<std::string, TypeId>> method_type_envs_;
  /// For each instance of a generic type, what it was made from.
  std::unordered_map<TypeId, GenericOrigin> generic_origins_;
  /// How deep the type arguments of each instance are nested in each other.
  std::unordered_map<TypeId, std::uint32_t> instance_depths_;
  bool has_endless_instances_ = false; ///< That instances need others without end was reported.
  /// What is being found out about types (OperatorMethods), to end in a type that contains itself.
  std::set<std::pair<TypeId, int>> deciding_;
  /// Bounds of the type parameters of the generic being checked.
  std::map<TypeId, std::vector<Bound>> param_bounds_;
  /// Index in `mod_` of each struct that has a type, by qualified name.
  std::map<std::string, std::uint32_t> struct_name_to_id_;
  /// Type of each struct in `struct_name_to_id_`.
  std::map<std::string, TypeId> struct_name_to_type_;
  /// Index in `mod_` of each enum that has a type, by qualified name.
  std::map<std::string, std::uint32_t> enum_name_to_id_;
  /// Type of each enum in `enum_name_to_id_`.
  std::map<std::string, TypeId> enum_name_to_type_;
  /// Index in `mod_` of each interface, by qualified name.
  std::map<std::string, std::uint32_t> interface_name_to_id_;
  /// What the next type that is resolved may be an interface for.
  InterfaceUse interface_use_ = InterfaceUse::None;
  /// What `Self` is in each interface in `interface_name_to_id_`.
  std::map<std::string, TypeId> interface_name_to_type_;
  /// Types that the program puts in an `Any`.
  std::set<TypeId> any_sources_;
  /// Interfaces that a `*I` pattern names on an `Any`.
  std::set<TypeId> matched_ifaces_;
  /// Pairs of interface and type already decided for `HirModule::any_fits`.
  std::set<std::pair<TypeId, TypeId>> any_fits_decided_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_STATE_TYPES_HPP
