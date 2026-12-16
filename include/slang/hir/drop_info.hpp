/// @file
/// @brief Queries describing which HIR types and expressions own resources.

#ifndef SLANG_HIR_DROP_INFO_HPP
#define SLANG_HIR_DROP_INFO_HPP

#include <string>
#include <string_view>

#include "slang/hir/hir.hpp"

namespace slang {
namespace hir {

/// @brief Returns the runtime destructor of a managed handle type.
/// @param types Type table that interned @p id.
/// @param id Type to query.
/// @return Runtime symbol, or an empty view when @p id is not a runtime handle.
[[nodiscard]] std::string_view handle_drop_fn(const TypeTable& types, TypeId id);

/// @brief Returns the runtime function that duplicates a handle of type @p id.
///
/// Arbitrary-precision numbers behave as plain values; channels, shared
/// regions, functions, and `Any` as reference-counted handles. So using one by value duplicates it
/// instead of requiring `move`. `*_clone` symbols return a new handle;
/// `*_retain` symbols return nothing and the same handle is shared.
/// @param types Type table that interned @p id.
/// @param id Type to query.
/// @return Runtime symbol, or an empty view when @p id must be moved explicitly.
[[nodiscard]] std::string_view handle_clone_fn(const TypeTable& types, TypeId id);

/// @brief Reports whether destroying a value of type @p id has any effect.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return `true` for runtime handles, types with a `drop` method, and
///         aggregates that contain one by value.
[[nodiscard]] bool type_needs_drop(const HirModule& mod, TypeId id);

/// @brief Reports whether a value of type @p id may own memory in a region,
///        which has to be copied out when the value outlives that region.
///
/// References and shared boxes are not followed: they do not own what they
/// point to.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return `true` for `String`, the std containers, and aggregates that hold one
///         by value.
[[nodiscard]] bool type_needs_relocate(const HirModule& mod, TypeId id);

/// @brief Returns whether a value of a type holds a `*mut T` or `[]mut T`,
///        directly or in a part.
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @return `true` when a copy would give a value a second writer.
[[nodiscard]] bool type_holds_mut(const HirModule& mod, TypeId id);

/// @brief Reports whether a value of type @p id may refer to memory it does
///        not own, so the borrow checker has to follow it.
///
/// A `RawPtr` is memory that a container manages itself, not a reference; what
/// the container holds is described by its type arguments.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return `true` for pointers, slices, `str`, function values, tasks,
///         `Any`, interfaces, and aggregates or instances holding one.
[[nodiscard]] bool type_holds_reference(const HirModule& mod, TypeId id);

/// @brief Names the destructor of @p id for diagnostics and HIR dumps.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return Runtime symbol, user method (`File.drop`), or `drop_glue` for an
///         aggregate that only has droppable members.
[[nodiscard]] std::string drop_fn_name(const HirModule& mod, TypeId id);

/// @brief Reports whether evaluating @p expr yields a value stored elsewhere.
///
/// The variable, field, element, or pointee keeps ownership, so such a value
/// must not be destroyed by whoever evaluated it. Every other expression
/// produces a fresh value that its consumer owns.
/// @param expr Expression to classify.
/// @return `true` for unmoved locals, fields, elements, and dereferences.
[[nodiscard]] bool is_borrowed_value(const HirExpr& expr);

/// @brief Reports whether a closure captures a value of type @p id by reference.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Captured type.
/// @param is_move `true` for a `move x` capture.
/// @return `true` when the closure environment stores a pointer to the binding.
[[nodiscard]] bool is_capture_by_ref(const HirModule& mod, TypeId id,
                                     bool is_move);

} // namespace hir
} // namespace slang

#endif // SLANG_HIR_DROP_INFO_HPP
