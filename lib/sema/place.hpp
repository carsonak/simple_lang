/// @file
/// @brief Whether a place in the typed HIR may be written to.

#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <variant>

#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

/// @brief What to do when a closure changes a name that it captured.
inline constexpr std::string_view kCaptureHint =
    "copies of a closure share what it captured, so it cannot change there: "
    "capture 'name.&mut' to change the variable outside, or keep the value in a "
    "'Cell'";

/// @brief Tells whether a local is a name that the closure captured.
/// @param fn Function that declares it.
/// @param id The local.
/// @return `false` for parameters and for variables of the body.
[[nodiscard]] inline bool is_captured(const hir::HirFunction& fn, hir::LocalId id)
{
    return std::ranges::find(fn.capture_unpack_locals, id) !=
           fn.capture_unpack_locals.end();
}

/// @brief What makes a place read-only; both members are null if it is not.
struct ReadOnly {
    /// Name of the `const` variable or module symbol the place is part of.
    const std::string* constant = nullptr;
    /// Whether `constant` is declared at module level.
    bool is_global = false;
    /// Whether `constant` is a name that the closure captured.
    bool is_captured = false;
    /// The `*T` or `[]T` value the place is reached through.
    const hir::HirExpr* through = nullptr;

    /// @brief Returns whether the place may be written to.
    /// @return `true` if nothing is in the way.
    [[nodiscard]] bool writable() const
    {
        return constant == nullptr && through == nullptr;
    }
};

/// @brief Finds what, if anything, forbids writing to a place.
/// @param types Type table of the module.
/// @param fn Function that declares the locals the place names.
/// @param place Expression naming the place; a temporary is writable.
/// @return The `const` variable or read-only reference in the way.
/// @note A `*mut T` or `[]mut T` allows writing whatever holds it.
[[nodiscard]] inline ReadOnly find_read_only(const hir::TypeTable& types,
                                             const hir::HirFunction& fn,
                                             const hir::HirExpr* place)
{
    while (place != nullptr) {
        const hir::HirExpr* owner = nullptr;
        const hir::HirExpr* pointer = nullptr;
        if (const auto* ref = std::get_if<hir::HirLocalRef>(&place->kind)) {
            if (fn.locals[ref->local_id].is_const)
                return {.constant = &ref->name,
                        .is_captured = is_captured(fn, ref->local_id)};
            return {};
        }
        // Module constants and functions never change.
        if (const auto* ref = std::get_if<hir::HirGlobalRef>(&place->kind))
            return {.constant = &ref->name, .is_global = true};
        if (const auto* field = std::get_if<hir::HirField>(&place->kind)) {
            (field->auto_deref ? pointer : owner) = field->target.get();
        } else if (const auto* deref =
                       std::get_if<hir::HirDeref>(&place->kind)) {
            pointer = deref->target.get();
        } else if (const auto* index =
                       std::get_if<hir::HirIndex>(&place->kind)) {
            const auto& kind = types.get(index->target->type).kind;
            if (std::holds_alternative<hir::ArrayType>(kind))
                owner = index->target.get();
            else if (const auto* slice = std::get_if<hir::SliceType>(&kind);
                     slice != nullptr && !slice->is_mut)
                return {.through = index->target.get()};
        }
        if (pointer != nullptr) {
            const auto* ptr = std::get_if<hir::PointerType>(
                &types.get(pointer->type).kind);
            if (ptr != nullptr && !ptr->is_mut)
                return {.through = pointer};
        }
        place = owner;
    }
    return {};
}

}  // namespace slang::sema
