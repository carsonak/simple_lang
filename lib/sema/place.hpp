/// @file
/// @brief Whether a place in the typed HIR may be written to.

#pragma once

#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/hir/module.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <variant>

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
[[nodiscard]] inline bool is_captured(const hir::HirFunction& fn, hir::LocalId id) {
  return std::ranges::find(fn.capture_unpack_locals, id) != fn.capture_unpack_locals.end();
}

/// @brief What makes a place read-only; all pointers are null if nothing does.
struct ReadOnly {
  /// Name of the `const` variable or module symbol the place is part of.
  const std::string* constant = nullptr;
  /// Whether `constant` is declared at module level.
  bool is_global = false;
  /// Whether `constant` is a name that the closure captured.
  bool is_captured = false;
  /// The `*T` or `[]T` value the place is reached through.
  const hir::HirExpr* through = nullptr;
  /// A name in a pattern or loop for a part of a value that was reached through a `*T` or `[]T`.
  const std::string* shared_part = nullptr;

  /// @brief Returns whether the place may be written to.
  /// @return `true` if nothing is in the way.
  [[nodiscard]] bool writable() const {
    return constant == nullptr && through == nullptr && shared_part == nullptr;
  }
};

/// @brief Finds what, if anything, forbids writing to a place.
/// @param types Type table of the module.
/// @param fn Function that declares the locals the place names.
/// @param place Expression naming the place; a temporary is writable.
/// @param is_behind_mut Whether the question is about what a `*mut` in the place leads to, not
/// about the place itself. Then a `const` is not in the way, only a shared reference is.
/// @return The `const` variable or read-only reference in the way.
/// @note A `*mut T` or `[]mut T` allows writing also when a `const` holds it, but not when it is
/// itself reached through a `*T` or `[]T`: others may read there at the same time.
[[nodiscard]] inline ReadOnly find_read_only(const hir::TypeTable& types,
                                             const hir::HirFunction& fn, const hir::HirExpr* place,
                                             bool is_behind_mut = false) {
  while (place != nullptr) {
    const hir::HirExpr* owner = nullptr;
    const hir::HirExpr* pointer = nullptr;
    if (const auto* ref = std::get_if<hir::HirLocalRef>(&place->kind)) {
      const hir::HirLocal& local = fn.locals[ref->local_id];
      if (is_behind_mut && local.is_shared_part)
        return {.shared_part = &ref->name};
      if (local.is_const && !is_behind_mut)
        return {.constant = &ref->name, .is_captured = is_captured(fn, ref->local_id)};
      return {};
    }
    // Module constants and functions never change.
    if (const auto* ref = std::get_if<hir::HirGlobalRef>(&place->kind)) {
      if (is_behind_mut)
        return {};
      return {.constant = &ref->name, .is_global = true};
    }
    if (const auto* field = std::get_if<hir::HirField>(&place->kind)) {
      (field->auto_deref ? pointer : owner) = field->target.get();
    } else if (const auto* deref = std::get_if<hir::HirDeref>(&place->kind)) {
      pointer = deref->target.get();
    } else if (const auto* index = std::get_if<hir::HirIndex>(&place->kind)) {
      const auto& kind = types.get(index->target->type).kind;
      if (std::holds_alternative<hir::ArrayType>(kind)) {
        owner = index->target.get();
      } else if (const auto* slice = std::get_if<hir::SliceType>(&kind); slice != nullptr) {
        if (!slice->is_mut)
          return {.through = index->target.get()};
        owner = index->target.get();
        is_behind_mut = true;
      }
    }
    if (pointer != nullptr) {
      const auto* ptr = std::get_if<hir::PointerType>(&types.get(pointer->type).kind);
      if (ptr != nullptr && !ptr->is_mut)
        return {.through = pointer};
      owner = pointer;
      is_behind_mut = true;
    }
    place = owner;
  }
  return {};
}

/// @brief Marks names that stand for a part of a value, if a `*mut` in them only allows reading.
/// @param mod Module of the types.
/// @param fn Function that declares the names.
/// @param whole The value that was taken apart by a pattern or a loop.
/// @param names The names.
inline void mark_shared_parts(const hir::HirModule& mod, hir::HirFunction& fn,
                              const hir::HirExpr& whole, std::span<const hir::LocalId> names) {
  const auto* slice = std::get_if<hir::SliceType>(&mod.types.get(whole.type).kind);
  const bool is_shared = (slice != nullptr && !slice->is_mut) ||
                         !find_read_only(mod.types, fn, &whole, true).writable();
  for (const hir::LocalId id : names)
    fn.locals[id].is_shared_part = is_shared && hir::type_holds_mut(mod, fn.locals[id].type);
}

} // namespace slang::sema
