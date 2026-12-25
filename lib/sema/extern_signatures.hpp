/// @file
/// @brief What an `extern` function, which another language defines, may take and give back.

#ifndef SLANG_LIB_SEMA_EXTERN_SIGNATURES_HPP
#define SLANG_LIB_SEMA_EXTERN_SIGNATURES_HPP

#include "module_analyzer.hpp"

#include <memory>

namespace slang::sema {

/// @brief Reports each parameter, and a result, that the other language would not read as meant.
///
/// That is a struct whose fields may be stored in any order (S0065), and a value that holds SIMD
/// vectors in a way that C compilers do not agree on (S0067).
/// @param sema Owning semantic analyzer.
/// @param sig Signature of the `extern` function.
void check_extern_signature(ModuleAnalyzer& sema, const FnSig& sig);

/// @brief Prepares an argument for the `...` of a C function, whose declaration says nothing about
///        its type.
///
/// It may be what a parameter may be, except an array, and is widened as C does it: an integer
/// that is narrower than an `int` becomes one, and a smaller float a `double`.
/// @param sema Owning semantic analyzer. Receives errors.
/// @param arg The argument.
/// @return The value to pass.
[[nodiscard]] std::unique_ptr<hir::HirExpr> as_variadic_argument(ModuleAnalyzer& sema,
                                                                 std::unique_ptr<hir::HirExpr> arg);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_EXTERN_SIGNATURES_HPP
