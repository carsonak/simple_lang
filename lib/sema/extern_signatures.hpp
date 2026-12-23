/// @file
/// @brief What an `extern` function, which another language defines, may take and give back.

#ifndef SLANG_LIB_SEMA_EXTERN_SIGNATURES_HPP
#define SLANG_LIB_SEMA_EXTERN_SIGNATURES_HPP

#include "module_analyzer.hpp"

namespace slang::sema {

/// @brief Reports each parameter, and a result, that the other language would not read as meant.
///
/// That is a struct whose fields may be stored in any order (S0065), and a value that holds SIMD
/// vectors in a way that C compilers do not agree on (S0067).
/// @param sema Owning semantic analyzer.
/// @param sig Signature of the `extern` function.
void check_extern_signature(ModuleAnalyzer& sema, const FnSig& sig);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_EXTERN_SIGNATURES_HPP
