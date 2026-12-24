/// @file
/// @brief Compile-time constant evaluation, folding, and integer literal bounds checks.

#ifndef SLANG_LIB_SEMA_CONSTANTS_HPP
#define SLANG_LIB_SEMA_CONSTANTS_HPP

#include "slang/ast/fwd.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace slang::ast {
struct ArrayLitExpr;
struct BinaryExpr;
struct CallExpr;
struct UnaryExpr;
} // namespace slang::ast

namespace slang::sema {

using namespace slang::hir;

class ModuleAnalyzer;

/// @brief Evaluates module constants, array lengths, and literal integer bounds.
class Constants {
public:
  /// @brief Constructs the constant evaluator.
  /// @param analyzer Owning module analyzer.
  explicit Constants(ModuleAnalyzer& analyzer) : a_(analyzer) {}

  /// @brief `resolve_top_const`.
  /// @param name Input parameter.
  /// @param decl Input parameter.
  void resolve_top_const(const std::string& name, const ast::ConstDecl* decl);

  /// @brief Returns the type a constant has when none is written.
  /// @param value Input parameter.
  /// @return Computed result.
  [[nodiscard]] TypeId const_value_type(const ConstValue& value) const;

  /// @brief Reports an initializer that cannot be evaluated (`S0003`), unless it uses a constant
  ///        that has an error of its own.
  /// @param name Constant being defined.
  /// @param span Initializer.
  void report_not_constant(std::string_view name, source::SourceSpan span);

  /// @brief Reports a folded value that cannot have type @p type.
  /// @param what Names the value in the message.
  /// @param value Input parameter.
  /// @param type Input parameter.
  /// @param span Input parameter.
  void require_const_type(const ConstValue& value, TypeId type, std::string_view what,
                          source::SourceSpan span);

  /// @brief Folds one module constant and records it.
  /// @param name Input parameter.
  /// @param decl Input parameter.
  void define_const(const std::string& name, const ast::ConstDecl* decl);

  /// @brief Folds a constant array, written as a list or `[value; length]`.
  /// @param expected Written type, or `kInvalidTypeId`.
  /// @param name Input parameter.
  /// @param decl Input parameter.
  /// @param list Input parameter.
  void define_const_array(const std::string& name, const ast::ConstDecl* decl,
                          const ast::ArrayLitExpr& list, TypeId expected);

  /// @brief Evaluates the length of an array type or `[value; length]`.
  /// @return The length, or nothing after a diagnostic (`S0007`).
  /// @param expr Input parameter.
  std::optional<std::uint64_t> array_length(const ast::Expr* expr);

  /// @brief Returns the value of a constant, which it resolves first.
  /// @param name Full name, with its module.
  /// @return The value, or nothing when there is no such constant, it is an array, or it has an
  ///         error (then `const_failed_` is set).
  std::optional<ConstValue> const_value_of(const std::string& name);

  /// @brief `eval_const_expr`.
  /// @param expr Input parameter.
  /// @param expected Expected type, if any.
  /// @return Computed result.
  std::optional<ConstValue> eval_const_expr(const ast::Expr* expr, TypeId expected);
  /// @brief `default_int_type_for_literal`.
  /// @param val Input parameter.
  /// @return Computed result.
  TypeId default_int_type_for_literal(const BigInt& val) const;
  /// @brief `validate_int_fits_type`.
  /// @param val Input parameter.
  /// @param target Input parameter.
  /// @param span Input parameter.
  /// @return Whether it fits.
  bool validate_int_fits_type(const BigInt& val, TypeId target, source::SourceSpan span);
  /// @brief Reports a number with a fraction or an exponent that its type cannot hold (`S0004`).
  /// @param value The number as its type rounds it; infinite when it is too large.
  /// @param target Its type.
  /// @param span Where it stands.
  /// @return Whether it can.
  bool validate_float_fits_type(double value, TypeId target, source::SourceSpan span);

  /// @brief Reports text that is not UTF-8 (`S0040`).
  /// @param text Input parameter.
  /// @param span Input parameter.
  void require_text(std::string_view text, source::SourceSpan span);

private:
  /// @brief A value, and the type that a name or a cast in its expression gives it.
  struct Folded {
    ConstValue value;
    TypeId type = hir::kInvalidTypeId; ///< Invalid when only literals are in it.
  };

  /// @brief Computes an expression step by step, each one in the type that a program would use.
  /// @param expr Any expression; may be null.
  /// @param expected Type for what has none of its own.
  /// @return The value, or nothing when a program must compute it or it was reported.
  std::optional<Folded> fold(const ast::Expr* expr, TypeId expected);

  /// @brief Gives the result of a step its type: a whole number becomes a float where one is
  ///        wanted, and one that does not fit is reported (`S0004`).
  std::optional<Folded> settle(std::optional<ConstValue> value, TypeId own, TypeId expected,
                               source::SourceSpan span);

  /// @brief Looks up a constant of a module by its full name.
  std::optional<Folded> named_constant(const std::string& name);

  /// @brief Computes `-`, `+`, `~` and `not`.
  std::optional<Folded> fold_operator(const ast::UnaryExpr& e, TypeId expected,
                                      source::SourceSpan span);

  /// @brief Computes an operator between two values.
  std::optional<Folded> fold_operator(const ast::BinaryExpr& e, TypeId expected,
                                      source::SourceSpan span);

  /// @brief Answers `target_has(...)`, and what `std.target` asks.
  std::optional<ConstValue> target_question(const ast::CallExpr& e);

  ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_CONSTANTS_HPP
