/// @file
/// @brief Ownership pass over finished HIR: moves, implicit clones, diagnostics.

#ifndef SLANG_SEMA_OWNERSHIP_HPP
#define SLANG_SEMA_OWNERSHIP_HPP

#include "slang/diag/diagnostic.hpp"
#include "slang/hir/hir.hpp"

namespace slang::sema {

/// @brief Resolves who owns every value in @p mod.
///
/// Rules, for values whose type needs destruction:
/// - Returning or yielding a local moves it, also from inside a returned or
///   yielded variant, struct, tuple, or array literal.
/// - Any other by-value use of a local needs an explicit `move` (`S0023`).
/// - Numbers (`bigint`, `bigrat`, `bigfloat`) and shared handles (`Chan`,
///   `RcRegion`, `ArcRegion`) are duplicated instead.
/// - Values reached through a field, element, pointer, or borrowed binding
///   cannot be moved out (`S0024`), and cannot be boxed in `Any` (`S0025`).
/// - A binding must not be used after it may have been moved (`S0012`).
///
/// On return, `HirLocal::needs_drop` is set on exactly the bindings that own
/// their value, `HirLocalRef::is_move` marks every implicit move, and implicit
/// duplicates are wrapped in `__slang_clone` calls.
/// @param mod Lowered module to check and annotate in place.
/// @param diag Sink for ownership errors; each one is reported once.
void check_ownership(hir::HirModule& mod, diag::DiagnosticEngine& diag);

} // namespace slang::sema

#endif // SLANG_SEMA_OWNERSHIP_HPP
