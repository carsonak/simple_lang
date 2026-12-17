/// @file
/// @brief Types and conversions of expressions that the compiler computes.

#ifndef SLANG_LIB_SEMA_CONSTANT_TYPES_HPP
#define SLANG_LIB_SEMA_CONSTANT_TYPES_HPP

#include "module_analyzer.hpp"

#include <optional>

namespace slang::sema {

/// @brief Gives constants the same rules as expressions in a function.
class ConstantTypes {
public:
    /// @brief Works on the module under analysis.
    /// @param analyzer The analysis; outlives this object.
    explicit ConstantTypes(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

    /// @brief Finds the type that an expression has by itself.
    ///
    /// Reports operands of different types (`S0028`).
    /// @param expr Initializer of a constant, or a part of one.
    /// @return The type. The invalid type for literals alone, which take the
    ///         type that they are used as.
    TypeId of(const ast::Expr* expr);

    /// @brief Finds the type after `as`, in a function or outside of one.
    /// @param node Type as written.
    /// @return The type; the error type when it has an error.
    TypeId target(const ast::TypeNode* node);

    /// @brief Converts a value as `as` does while a program runs.
    /// @param value Value of the operand.
    /// @param to Type after `as`.
    /// @return The value; nothing when the compiler cannot compute it, or when
    ///         the conversion would stop the program.
    [[nodiscard]] std::optional<ConstValue> cast(const ConstValue& value,
                                                 TypeId to) const;

private:
    ModuleAnalyzer& sema_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_CONSTANT_TYPES_HPP
