/// @file
/// @brief Visits every expression of a function, nested ones included.

#ifndef SLANG_HIR_WALK_HPP
#define SLANG_HIR_WALK_HPP

#include "slang/hir/hir.hpp"

#include <functional>

namespace slang::hir {

/// @brief Calls @p visit for each expression in a block, nested ones included.
///
/// An expression comes before its parts. The bodies of closures are functions
/// of their own and are not entered.
/// @param block Block to walk; may be null.
/// @param visit Receives each expression.
void for_each_expression(const HirBlock* block,
                         const std::function<void(const HirExpr&)>& visit);

/// @brief Calls @p visit for an expression and for each one in it.
/// @param expr Expression to walk; may be null.
/// @param visit Receives each expression.
void for_each_expression(const HirExpr* expr,
                         const std::function<void(const HirExpr&)>& visit);

} // namespace slang::hir

#endif // SLANG_HIR_WALK_HPP
