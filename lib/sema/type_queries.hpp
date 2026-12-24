/// @file
/// @brief Questions about types that change nothing.

#ifndef SLANG_LIB_SEMA_TYPE_QUERIES_HPP
#define SLANG_LIB_SEMA_TYPE_QUERIES_HPP

#include "name_lookup.hpp"

#include <optional>
#include <set>
#include <string_view>

namespace slang::sema {

using namespace slang::hir;

/// @brief Answers what a type is and where it fits.
struct TypeQueries : NameLookup {
  using NameLookup::NameLookup;

  /// @brief Returns whether a value of type @p actual can be given where @p expected is wanted.
  /// @param actual Type of the value.
  /// @param expected Type wanted.
  /// @return `true` when it fits, if need be after a conversion.
  bool is_type_compatible(TypeId actual, TypeId expected) const noexcept;

  /// @brief Returns whether `value as dst` is defined for a value of type @p src.
  /// @param src Type of the value.
  /// @param dst Type after `as`.
  /// @return `true` when it is.
  [[nodiscard]] bool is_castable(TypeId src, TypeId dst) const;

  /// @brief Tests whether a type is made of one of the generic enums of `std.core`, whatever the
  ///        variants of other enums are called.
  /// @param type Any type.
  /// @param name `Option` or `Result`.
  /// @return `true` for that enum with any type arguments.
  [[nodiscard]] bool is_core_enum(TypeId type, std::string_view name) const;

  /// @brief Returns the error type when @p type is a `std.core.Result`.
  /// @param type Any type.
  /// @return The payload of `Err`.
  [[nodiscard]] std::optional<TypeId> result_error_type(TypeId type) const;

  /// @brief Returns whether destroying a value of type @p id runs a `drop` method of a struct whose
  ///        own fields hold references.
  ///
  /// Containers reach their elements only through their type arguments, which are checked in turn:
  /// `Vec![*Node]` is fine.
  /// @param id Any type.
  /// @param seen Types already looked at, to end in a recursive type.
  /// @return `true` when it does.
  [[nodiscard]] bool drop_sees_reference(TypeId id, std::set<TypeId>& seen) const;

  /// @brief Reports whether values of @p ty consist of several parts, so that the built-in
  ///        operators cannot apply.
  /// @param ty Type to classify.
  /// @return True for structs, enums, tuples, arrays, slices, unions, and `Any`.
  [[nodiscard]] bool is_compound(TypeId ty) const;

  /// @brief Returns whether codegen can switch on numbers of type @p type. Others are compared with
  ///        each pattern in turn.
  /// @param type Type of the matched value.
  /// @return `true` for integers of at most 64 bits.
  [[nodiscard]] bool has_word_tag(TypeId type) const;

  /// @brief Returns whether the type parameter @p type promises @p kind.
  /// @param type Any type.
  /// @param kind What to look for.
  /// @return `true` when a bound says so.
  [[nodiscard]] bool has_bound(TypeId type, Bound::Kind kind) const;

  /// @brief Returns whether a type stands for an unknown one.
  /// @param type Any type.
  /// @return `true` in the body of a generic function.
  [[nodiscard]] bool is_type_param(TypeId type) const;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_TYPE_QUERIES_HPP
