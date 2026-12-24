/// @file
/// @brief Analysis of test programs that need `std.core`, as all programs do.

#ifndef SLANG_TESTS_SUPPORT_CORE_MODULE_HPP
#define SLANG_TESTS_SUPPORT_CORE_MODULE_HPP

#include "slang/ast/declarations.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/module.hpp"
#include "slang/support/target_features.hpp"

#include <string_view>

/// @brief Analyzes a program as the compiler does, with `std.core` beside it.
/// @param name Name of the module.
/// @param program Parsed source, without imports.
/// @param diag Receives the errors.
/// @param target What it is compiled for.
/// @return Typed module.
[[nodiscard]] slang::hir::HirModule analyze_with_core(
    std::string_view name, const slang::ast::Program& program, slang::diag::DiagnosticEngine& diag,
    const slang::support::TargetInfo& target = slang::support::default_host_target_info());

#endif // SLANG_TESTS_SUPPORT_CORE_MODULE_HPP
