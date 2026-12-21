/// @file
/// @brief Validation of format specifiers against value types.

#ifndef SLANG_LIB_SEMA_FORMAT_SPECS_HPP
#define SLANG_LIB_SEMA_FORMAT_SPECS_HPP

#include "slang/ast/operators.hpp"
#include "slang/hir/types.hpp"

namespace slang::sema {

struct TypeQueries;

/// @brief Checks interpolated format specifiers against the formatted value's type.
class FormatSpecs {
public:
    /// @brief Constructs the format specifier checker.
    /// @param queries Shared type queries and diagnostic reporter.
    explicit FormatSpecs(TypeQueries& queries) : queries_(queries) {}

    /// @brief Validates @p spec for a value of type @p type, reporting `S0058` on mismatch.
    /// @param spec Parsed format specifier.
    /// @param type Resolved type of the formatted expression.
    void check(const ast::FormatSpec& spec, hir::TypeId type);

private:
    TypeQueries& queries_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_FORMAT_SPECS_HPP
