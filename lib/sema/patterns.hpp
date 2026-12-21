/// @file
/// @brief Pattern matching (`match`, `if const`, `select`) lowering and exhaustiveness checks.

#ifndef SLANG_LIB_SEMA_PATTERNS_HPP
#define SLANG_LIB_SEMA_PATTERNS_HPP

#include "analyzer_types.hpp"
#include "slang/ast/fwd.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstddef>
#include <memory>

namespace slang::ast {
struct PathPattern;
} // namespace slang::ast

namespace slang::sema {

class ModuleAnalyzer;

/// @brief Lowers `match`, pattern `if`, and `select` expressions and checks arm coverage.
class Patterns {
public:
    /// @brief Constructs the pattern lowering helper.
    /// @param analyzer Owning module analyzer.
    explicit Patterns(ModuleAnalyzer& analyzer) : a_(analyzer) {}

    /// @brief Binds pattern variables for one `match` arm.
    /// @param pat AST pattern to bind.
    /// @param is_const `true` for immutable bindings.
    /// @param scrut_ty Resolved scrutinee type.
    /// @param ha HIR match arm to populate.
    /// @param span Source span of the arm.
    void bind_match_pattern(const ast::Pattern* pat, bool is_const,
                            hir::TypeId scrut_ty, hir::HirMatchArm& ha,
                            source::SourceSpan span);

    /// @brief Lowers an `if` chain with at least one `if const pattern = value`.
    /// @param ie Whole chain.
    /// @param idx First branch to lower; the ones before it did not match.
    /// @param yields Receives the type of the chain.
    /// @param span Span of the chain.
    /// @return Nested `match` and `if` expressions.
    std::unique_ptr<hir::HirExpr> lower_pattern_if_expr(const ast::IfExpr& ie,
                                                        std::size_t idx,
                                                        YieldInfo& yields,
                                                        source::SourceSpan span);

    /// @brief Lowers a `select` expression over channels.
    /// @param se Source `select` expression.
    /// @param expected Expected result type, if known.
    /// @param span Source span.
    /// @return Lowered `select` expression.
    std::unique_ptr<hir::HirExpr> lower_select_expr(const ast::SelectExpr& se,
                                                    hir::TypeId expected,
                                                    source::SourceSpan span);

    /// @brief Reports values that no arm of @p hm handles (`S0033`).
    /// @param hm Lowered match.
    /// @param span Span of the match.
    void check_match_arms(const hir::HirMatch& hm, source::SourceSpan span);

    /// @brief Lowers a `match` expression or statement.
    /// @param me Source expression.
    /// @param expected Type required by the context, if known.
    /// @param span Span of the expression.
    /// @param discarded `true` for a statement; arms written as `=> value` may
    ///        then have unrelated types.
    /// @return Lowered expression.
    std::unique_ptr<hir::HirExpr> lower_match_expr(const ast::MatchExpr& me,
                                                   hir::TypeId expected,
                                                   source::SourceSpan span,
                                                   bool discarded = false);

private:
    void bind_variant_payload(const ast::PathPattern& p,
                              const hir::HirEnumVariant& v, bool is_const,
                              hir::HirMatchArm& ha, source::SourceSpan span);

    ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_PATTERNS_HPP
