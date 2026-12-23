/// @file
/// @brief Analysis of test programs that need `std.core`, as all programs do.

#ifndef SLANG_TESTS_SUPPORT_CORE_MODULE_HPP
#define SLANG_TESTS_SUPPORT_CORE_MODULE_HPP

#include "slang/ast/declarations.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/module.hpp"

#include <string_view>

/// @brief Analyzes a program as the compiler does, with `std.core` beside it.
/// @param name Name of the module.
/// @param program Parsed source, without imports.
/// @param diag Receives the errors.
/// @return Typed module.
[[nodiscard]] slang::hir::HirModule analyze_with_core(std::string_view name,
                                                      const slang::ast::Program& program,
                                                      slang::diag::DiagnosticEngine& diag);

#endif // SLANG_TESTS_SUPPORT_CORE_MODULE_HPP
