/// @file
/// @brief Array lengths that are type parameters: `fun f![N: usize](a: [N]i64)`.

#ifndef SLANG_LIB_SEMA_LENGTHS_HPP
#define SLANG_LIB_SEMA_LENGTHS_HPP

#include "module_analyzer.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace slang::sema {

/// @brief Answers questions about lengths among the type arguments.
///
/// A length is an interned type (`LengthType`), so that it travels with the other
/// type arguments. No value has such a type.
class Lengths {
public:
    /// @brief Works on the module under analysis.
    /// @param analyzer The analysis; outlives this object.
    explicit Lengths(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

    /// @brief Tells whether a type argument is a length.
    /// @param type Argument, or parameter of the body that is checked.
    /// @return `true` for `3` and for an `N: usize`.
    [[nodiscard]] bool is_length(TypeId type) const;

    /// @brief Resolves a type argument, which may be a length.
    /// @param node Argument as written: a type, a number, or a constant.
    /// @param env Type parameters that are known here.
    /// @param self Type that `Self` stands for, or an empty string.
    /// @return The argument, or the error type.
    TypeId argument(const ast::TypeNode* node,
                    const std::map<std::string, TypeId>& env,
                    const std::string& self);

    /// @brief Makes an array type.
    /// @param elem Type of the elements.
    /// @param length Constant, or the name of a length parameter.
    /// @param env Type parameters that are known here.
    /// @return The type, or nothing after an error.
    std::optional<TypeId> array_of(TypeId elem, const ast::Expr* length,
                                   const std::map<std::string, TypeId>& env);

    /// @brief Returns the length of an array as a type argument.
    /// @param array Type of the array.
    /// @return The number or the parameter.
    TypeId of(const ArrayType& array);

    /// @brief Returns the number that a length parameter stands for.
    /// @param name Name in the program.
    /// @return The number; nothing for other names, and in the check of a body.
    [[nodiscard]] std::optional<BigInt> number(std::string_view name) const;

    /// @brief Lowers the name of a length parameter in an expression.
    /// @param name Name in the program.
    /// @param span Where it is.
    /// @return A `usize`, or null when the name is something else.
    std::unique_ptr<HirExpr> read(std::string_view name, source::SourceSpan span);

private:
    /// @brief Finds a length parameter by its name.
    /// @return Its type argument, or the invalid type.
    [[nodiscard]] TypeId find(std::string_view name,
                              const std::map<std::string, TypeId>& env) const;

    /// @brief Turns the value of a constant into an argument.
    TypeId from_constant(const ast::Expr* constant);

    ModuleAnalyzer& sema_; ///< The analysis.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_LENGTHS_HPP
