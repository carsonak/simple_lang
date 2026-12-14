/// @file
/// @brief Two-pass semantic analyzer: Pass 1 symbol indexer and Pass 2 Typed HIR lowering.

#ifndef SLANG_SEMA_SEMA_HPP
#define SLANG_SEMA_SEMA_HPP

#include <span>
#include <string>
#include <string_view>

#include "slang/ast/ast.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/hir.hpp"
#include "slang/support/logger.hpp"

namespace slang {
/// @brief Name resolution, type checking, monomorphization, ownership, region, and HIR lowering.
namespace sema {

/// @brief Two-pass frontend analyzer turning one or more parsed AST Programs
///        (all `.sl` files in a module) into a verified Typed hir::HirModule.
class SemanticAnalyzer {
public:
    /// @brief Constructs a semantic analyzer bound to a diagnostic engine and optional logger.
    /// @param diag Diagnostic engine receiving `S0001..` semantic diagnostics.
    /// @param logger Optional logger for `Sema` and `Hir` phase timings and traces.
    explicit SemanticAnalyzer(diag::DiagnosticEngine& diag,
                              support::Logger* logger = nullptr) noexcept;

    /// @brief Analyzes a single-file Program into a Typed HirModule.
    /// @param module_name Canonical module name.
    /// @param program Parsed AST Program.
    /// @return Lowered Typed HirModule (check `diag.has_errors()` for validity).
    [[nodiscard]] hir::HirModule analyze(std::string_view module_name,
                                         const ast::Program& program);

    /// @brief Analyzes a multi-file module (Directory = Module) with order-independent Pass 1 indexing.
    /// @param module_name Canonical module name.
    /// @param programs All parsed AST Programs belonging to this module.
    /// @return Lowered Typed HirModule.
    [[nodiscard]] hir::HirModule
    analyze_module(std::string_view module_name,
                   std::span<const ast::Program* const> programs);

private:
    diag::DiagnosticEngine& diag_;
    support::Logger* logger_;
};

} // namespace sema
} // namespace slang

#endif // SLANG_SEMA_SEMA_HPP
