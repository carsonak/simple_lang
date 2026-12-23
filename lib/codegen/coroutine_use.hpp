/// @file
/// @brief Decides whether a test needs the scheduler. uses_coroutines() says it for a program.
#ifndef SLANG_LIB_CODEGEN_COROUTINE_USE_HPP
#define SLANG_LIB_CODEGEN_COROUTINE_USE_HPP

#include "slang/hir/module.hpp"

namespace slang::codegen {

/// @brief Tells whether a function, or one that it calls directly or through others, uses
///        coroutines or waits.
/// @param hir The module that holds the functions.
/// @param root The function to start from.
/// @return `true` when one does.
[[nodiscard]] bool function_uses_coroutines(const hir::HirModule& hir,
                                            const hir::HirFunction& root);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_COROUTINE_USE_HPP
