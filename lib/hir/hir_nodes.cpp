/// @file
/// @brief Out-of-line `std::default_delete` definitions for HIR node types.

#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"

// Doxygen does not know the template of the standard library.
/// @cond
void std::default_delete<slang::hir::HirExpr>::operator()(
    const slang::hir::HirExpr* p) const noexcept {
  delete p;
}

void std::default_delete<slang::hir::HirStmt>::operator()(
    const slang::hir::HirStmt* p) const noexcept {
  delete p;
}

void std::default_delete<slang::hir::HirBlock>::operator()(
    const slang::hir::HirBlock* p) const noexcept {
  delete p;
}

/// @endcond
