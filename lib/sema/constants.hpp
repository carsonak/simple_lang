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

    /// @brief Reports an initializer that cannot be evaluated (`S0003`), unless
    ///        it uses a constant that has an error of its own.
    /// @param name Constant being defined.
    /// @param span Initializer.
    void report_not_constant(std::string_view name, source::SourceSpan span);

    /// @brief Reports a folded value that cannot have type @p type.
    /// @param what Names the value in the message.
    /// @param value Input parameter.
    /// @param type Input parameter.
    /// @param span Input parameter.
    void require_const_type(const ConstValue& value, TypeId type,
                            std::string_view what, source::SourceSpan span);

    /// @brief Folds one module constant and records it.
    /// @param name Input parameter.
    /// @param decl Input parameter.
    void define_const(const std::string& name, const ast::ConstDecl* decl);

    /// @brief Folds a constant array, written as a list or `[value; length]`.
    /// @param expected Written type, or `kInvalidTypeId`.
    /// @param name Input parameter.
    /// @param decl Input parameter.
    /// @param list Input parameter.
    void define_const_array(const std::string& name,
                            const ast::ConstDecl* decl,
                            const ast::ArrayLitExpr& list, TypeId expected);

    /// @brief Evaluates the length of an array type or `[value; length]`.
    /// @return The length, or nothing after a diagnostic (`S0007`).
    /// @param expr Input parameter.
    std::optional<std::uint64_t> array_length(const ast::Expr* expr);

    /// @brief Returns the value of a constant, which it resolves first.
    /// @param name Full name, with its module.
    /// @return The value, or nothing when there is no such constant, it is an
    ///         array, or it has an error (then `const_failed_` is set).
    std::optional<ConstValue> const_value_of(const std::string& name);

    /// @brief `eval_const_expr`.
    /// @param expr Input parameter.
    /// @param expected Expected type, if any.
    /// @return Computed result.
    std::optional<ConstValue> eval_const_expr(const ast::Expr* expr,
                                              TypeId expected);
    /// @brief `default_int_type_for_literal`.
    /// @param val Input parameter.
    /// @return Computed result.
    TypeId default_int_type_for_literal(const BigInt& val) const;
    /// @brief `validate_int_fits_type`.
    /// @param val Input parameter.
    /// @param target Input parameter.
    /// @param span Input parameter.
    void validate_int_fits_type(const BigInt& val, TypeId target,
                                source::SourceSpan span);

    /// @brief Reports text that is not UTF-8 (`S0040`).
    /// @param text Input parameter.
    /// @param span Input parameter.
    void require_text(std::string_view text, source::SourceSpan span);


private:
    ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_CONSTANTS_HPP
