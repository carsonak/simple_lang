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
  void bind_match_pattern(const ast::Pattern* pat, bool is_const, hir::TypeId scrut_ty,
                          hir::HirMatchArm& ha, source::SourceSpan span);

  /// @brief Reports names of an `if var` that cannot be copies of their own (`S0005`).
  /// @param whole Value that the pattern takes apart.
  /// @param arm Arm with the names. A temporary hands its parts over.
  void check_copies(const hir::HirExpr& whole, const hir::HirMatchArm& arm);

  /// @brief Lowers an `if` chain with at least one `if const pattern = value`.
  /// @param ie Whole chain.
  /// @param idx First branch to lower; the ones before it did not match.
  /// @param yields Receives the type of the chain.
  /// @param span Span of the chain.
  /// @return Nested `match` and `if` expressions.
  std::unique_ptr<hir::HirExpr> lower_pattern_if_expr(const ast::IfExpr& ie, std::size_t idx,
                                                      YieldInfo& yields, source::SourceSpan span);

  /// @brief Tests whether what stands before a variant in a pattern is the enum that is matched.
  /// @param path The pattern's path, such as `Light.Red`; the last part is the variant.
  /// @param type The enum that is matched.
  /// @param span The pattern.
  /// @return `true` also for a variant on its own.
  bool names_enum(std::span<const std::string_view> path, TypeId type, source::SourceSpan span);

  /// @brief Reports values that no arm of @p hm handles, and arms that nothing gets to (`S0033`).
  /// @param hm Lowered match.
  /// @param span Span of the match.
  void check_match_arms(const hir::HirMatch& hm, source::SourceSpan span);

  /// @brief Lowers a `match` expression or statement.
  /// @param me Source expression.
  /// @param expected Type required by the context, if known.
  /// @param span Span of the expression.
  /// @param discarded `true` for a statement; arms written as `=> value` may then have unrelated
  ///        types.
  /// @return Lowered expression.
  std::unique_ptr<hir::HirExpr> lower_match_expr(const ast::MatchExpr& me, hir::TypeId expected,
                                                 source::SourceSpan span, bool discarded = false);

private:
  /// @brief Lowers the value that patterns take apart.
  ///
  /// For a pointer to an enum or a `Union`, that is its target, and names in the patterns are then
  /// pointers to the parts: `*mut T` for a `*mut`, and `*T` for a `*`.
  /// @param value Value as written.
  /// @return The value, or the place behind the pointer.
  std::unique_ptr<hir::HirExpr> lower_matched(const ast::Expr* value);

  /// @brief Declares a name of a pattern in the scope of its arm.
  /// @param arm Arm that receives the name.
  /// @param name Name as written.
  /// @param type Type of the part.
  /// @param is_const `false` for `if var`.
  /// @param span Where it is written.
  void bind_part(hir::HirMatchArm& arm, std::string_view name, hir::TypeId type, bool is_const,
                 source::SourceSpan span);

  /// @brief Makes the pointers that the names of an arm stand for, at the start of its body.
  /// @param arm Arm with its body.
  void take_pointers(hir::HirMatchArm& arm);

  void bind_variant_payload(const ast::PathPattern& p, const hir::HirEnumVariant& v, bool is_const,
                            hir::HirMatchArm& ha, source::SourceSpan span);

  /// @brief A name for a pointer to a part.
  struct PartPointer {
    hir::LocalId pointer; ///< The name in the program.
    hir::LocalId part;    ///< Hidden name of the part itself.
  };

  ModuleAnalyzer& a_;
  std::optional<bool> lent_as_mut_ =
      {};                             ///< Set while a pointer is matched: whether it is a `*mut`.
  std::vector<PartPointer> pointers_; ///< Those of the arm that is lowered.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_PATTERNS_HPP
