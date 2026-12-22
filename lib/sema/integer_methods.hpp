/// @file
/// @brief Methods of fixed-width integers that say what happens when a result
///        does not fit.

#ifndef SLANG_LIB_SEMA_INTEGER_METHODS_HPP
#define SLANG_LIB_SEMA_INTEGER_METHODS_HPP

#include "module_analyzer.hpp"
#include "slang/support/spelling.hpp"

#include <memory>

namespace slang::sema {

/// @brief Lowers `checked_add`, `wrapping_add`, `checked_as![T]` and so on.
class IntegerMethods {
public:
    /// @brief Prepares the use in one analysis.
    /// @param analyzer The analysis.
    explicit IntegerMethods(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

    /// @brief Lowers a call of such a method.
    /// @param recv Lowered receiver; taken only when a method is found.
    /// @param recv_ty Type of the receiver, behind a pointer if it is one.
    /// @param fld Receiver and method as written.
    /// @param call Call as written.
    /// @param span Span of the call.
    /// @return Null when @p recv_ty is no fixed-width integer or has no such method.
    std::unique_ptr<HirExpr> lower(std::unique_ptr<HirExpr>& recv, TypeId recv_ty,
                                   const ast::FieldExpr& fld,
                                   const ast::CallExpr& call,
                                   source::SourceSpan span);

    /// @brief Offers the names of these methods to @p near.
    /// @param near Collects names near a misspelled method.
    static void offer_names(support::Closest& near);

    /// @brief Returns `Option![value]`.
    /// @param value Type inside.
    /// @param span Span of the call, for an error.
    /// @return The error type, after reporting, when std.core is not loaded.
    TypeId option_of(TypeId value, source::SourceSpan span);

private:

    ModuleAnalyzer& sema_; ///< The analysis.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_INTEGER_METHODS_HPP
