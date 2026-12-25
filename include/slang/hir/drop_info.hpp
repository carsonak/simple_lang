/// @file
/// @brief Queries describing which HIR types and expressions own resources.

#ifndef SLANG_HIR_DROP_INFO_HPP
#define SLANG_HIR_DROP_INFO_HPP

#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace slang::hir {

/// @brief Returns the runtime destructor of a managed handle type.
/// @param types Type table that interned @p id.
/// @param id Type to query.
/// @return Runtime symbol, or an empty view when @p id is not a runtime handle.
[[nodiscard]] std::string_view handle_drop_fn(const TypeTable& types, TypeId id);

/// @brief Returns the runtime function that duplicates a handle of type @p id.
///
/// Arbitrary-precision numbers behave as plain values; channels, shared regions, functions, and
/// `Any` as reference-counted handles. So using one by value duplicates it instead of requiring
/// `move`. `*_clone` symbols return a new handle; `*_retain` symbols return nothing and the same
/// handle is shared.
/// @param types Type table that interned @p id.
/// @param id Type to query.
/// @return Runtime symbol, or an empty view when @p id must be moved explicitly.
[[nodiscard]] std::string_view handle_clone_fn(const TypeTable& types, TypeId id);

/// @brief Reports whether destroying a value of type @p id has any effect.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return `true` for runtime handles, types with a `drop` method, and aggregates that contain one
///         by value.
[[nodiscard]] bool type_needs_drop(const HirModule& mod, TypeId id);

/// Tells whether the function with a name may wait.
using FunctionMayWait = std::function<bool(const std::string& name)>;

/// @brief Reports whether destroying a value of type @p id may have to wait: a task is waited for,
///        and a `drop` method can do anything.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @param may_wait Asked for `drop` methods.
/// @return `true` when the function that destroys it may stop.
[[nodiscard]] bool dropping_may_wait(const HirModule& mod, TypeId id,
                                     const FunctionMayWait& may_wait);

/// @brief Reports whether a value of type @p id may own memory in a region, which has to be copied
///        out when the value outlives that region.
///
/// References and shared boxes are not followed: they do not own what they point to.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return `true` for `String`, the std containers, and aggregates that hold one by value.
[[nodiscard]] bool type_needs_relocate(const HirModule& mod, TypeId id);

/// @brief Reports whether a value of type @p id has a `*mut` or `[]mut` through which something can
///        be reached that may own memory in a region.
///
/// What a container, a closure or an `Any` holds is not looked at.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return `true` for `*mut Vec![i64]`, `[]mut String`, and a pointer to an interface, whose type
///   is not known.
[[nodiscard]] bool type_lends_owners(const HirModule& mod, TypeId id);

/// @brief Returns whether a value of a type holds a `*mut T` or `[]mut T`, directly or in a part.
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @return `true` when a copy would give a value a second writer.
[[nodiscard]] bool type_holds_mut(const HirModule& mod, TypeId id);

/// @brief Reports whether a function that is given a value of type @p id may store something with
/// it
///        that outlives the call.
///
/// That takes a way to change what the value does not own: a `*mut T`, a `*T` or a counted owner of
/// a cell, or a value that may hide such a thing, like a closure or an interface.
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @return `false` for a `RawPtr` too, which says nothing about its memory.
[[nodiscard]] bool type_leads_to_places(const HirModule& mod, TypeId id);

/// @brief Reports whether a value of type @p id may refer to memory it does not own, so the borrow
///        checker has to follow it.
///
/// A `RawPtr` is memory that a container manages itself, not a reference; what the container holds
/// is described by its type arguments.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return `true` for pointers, slices, `str`, function values, tasks, `Any`, interfaces, and
///         aggregates or instances holding one.
[[nodiscard]] bool type_holds_reference(const HirModule& mod, TypeId id);

/// @brief Lists what a value of a type consists of: the type itself, and that of each part it holds
///        by value, however deep.
/// @param mod Module that owns the types.
/// @param id Type to take apart.
/// @return Each type once.
[[nodiscard]] std::vector<TypeId> parts_by_value(const HirModule& mod, TypeId id);

/// @brief Names the destructor of @p id for diagnostics and HIR dumps.
/// @param mod Module that owns the type table and nominal declarations.
/// @param id Type to query.
/// @return Runtime symbol, user method (`File.drop`), or `drop_glue` for an aggregate that only has
///         droppable members.
[[nodiscard]] std::string drop_fn_name(const HirModule& mod, TypeId id);

/// @brief Reports whether evaluating @p expr yields a value stored elsewhere.
///
/// The variable, field, element, or pointee keeps ownership, so such a value must not be destroyed
/// by whoever evaluated it. Every other expression produces a fresh value that its consumer owns.
/// @param expr Expression to classify.
/// @return `true` for unmoved locals, fields, elements, and dereferences.
[[nodiscard]] bool is_borrowed_value(const HirExpr& expr);

} // namespace slang::hir

#endif // SLANG_HIR_DROP_INFO_HPP
