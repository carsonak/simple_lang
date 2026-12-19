/// @file
/// @brief Functions called on a type rather than a value: `i64.from_str(text)`,
///        and `T.from_str(text)` on a type parameter.

#ifndef SLANG_LIB_SEMA_STATIC_CALLS_HPP
#define SLANG_LIB_SEMA_STATIC_CALLS_HPP

#include "module_analyzer.hpp"

#include <memory>
#include <optional>
#include <string_view>

namespace slang::sema {

/// @brief Lowers calls of the functions of a type that a type parameter or
///        the name of a built-in number type names.
class StaticCalls {
public:
    /// @brief Prepares the use in one analysis.
    /// @param analyzer The analysis.
    explicit StaticCalls(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

    /// @brief Lowers `Type.method(args)` when `Type` is a type parameter, or
    ///        a built-in number type and the method is `from_str`.
    /// @param fld The type and the method as written.
    /// @param site The call.
    /// @return Null when the target names no such type.
    std::unique_ptr<HirExpr> lower(const ast::FieldExpr& fld, CallSite& site);

    /// @brief Tells whether a built-in type fits `std.core.FromStr`: every
    ///        number type, integers of at most 128 bits.
    /// @param type The type.
    /// @return `true` when it does.
    [[nodiscard]] bool is_parsed_number(TypeId type) const;

private:
    /// @brief Finds the type that the target of a call names.
    /// @param target What stands before the method.
    /// @param method The method, since built-in names count for `from_str` only.
    /// @return The type, or nothing.
    std::optional<TypeId> named_type(const ast::Expr* target,
                                     std::string_view method);

    /// @brief Lowers `T.method(args)` while a generic body is checked, where
    ///        only the bounds of `T` say what it has.
    /// @param param The type parameter.
    /// @param method The method.
    /// @param site The call.
    /// @return The call, or an error after reporting.
    std::unique_ptr<HirExpr> through_bounds(TypeId param, std::string_view method,
                                            CallSite& site);

    /// @brief Lowers `from_str` of a built-in number type.
    /// @param type The type.
    /// @param site The call.
    /// @return The call, or an error after reporting.
    std::unique_ptr<HirExpr> parse_number(TypeId type, CallSite& site);

    ModuleAnalyzer& sema_; ///< The analysis.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_STATIC_CALLS_HPP
