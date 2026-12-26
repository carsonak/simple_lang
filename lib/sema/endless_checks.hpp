/// @file
/// @brief Warnings for recursion and loops that are provably endless (`W0010`, `W0011`), and
///        reachability helpers for `for { }` loops (`W0003`).

#ifndef SLANG_LIB_SEMA_ENDLESS_CHECKS_HPP
#define SLANG_LIB_SEMA_ENDLESS_CHECKS_HPP

#include "slang/diag/diagnostic.hpp"
#include "slang/hir/module.hpp"
#include "slang/hir/statements.hpp"

namespace slang::sema {

/// @brief Reports whether any `break` statement inside @p loop targets @p loop itself.
///
/// Unlabeled `break` statements inside nested loops target those inner loops, not @p loop.
/// Closure bodies are separate functions and are not entered.
/// @param loop The `HirFor` loop to inspect.
/// @return `true` when at least one `break` inside @p loop targets it.
[[nodiscard]] bool has_break_targeting_loop(const hir::HirFor& loop);

/// @brief Checks module functions for provably non-terminating recursion (`W0010`) and condition
///        loops whose variables cannot change and that cannot exit (`W0011`).
/// @param mod Analyzed HIR module.
/// @param diag Diagnostic sink.
/// @param check_recursion When `true`, also checks unconditional recursion and identical-argument
///        self-call branches; pass `false` while checking uninstantiated generic bodies.
void check_endless(const hir::HirModule& mod, diag::DiagnosticEngine& diag,
                   bool check_recursion = true);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ENDLESS_CHECKS_HPP
