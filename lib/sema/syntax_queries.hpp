/// @file
/// @brief Questions about syntax that need no state of the analyzer.

#ifndef SLANG_LIB_SEMA_SYNTAX_QUERIES_HPP
#define SLANG_LIB_SEMA_SYNTAX_QUERIES_HPP

#include "analyzer_types.hpp"
#include "slang/ast/ast.hpp"

#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace slang::sema {

/// @brief Returns whether a field type is written as `RawPtr`.
/// @param node Field type annotation.
[[nodiscard]] bool is_raw_ptr_name(const ast::TypeNode* node);

/// @brief Returns the module part of a canonical name (`a.b.T` -> `a.b`).
[[nodiscard]] std::string module_prefix_of(std::string_view canonical);

/// @brief Returns the built-in bound that @p name stands for.
[[nodiscard]] std::optional<Bound::Kind> builtin_bound(std::string_view name);

/// @brief Returns whether @p e is a number literal, possibly negated.
[[nodiscard]] bool is_number_literal(const ast::Expr* e);

/// @brief Returns whether @p node mentions any of the type parameters in @p names.
[[nodiscard]] bool mentions_generic(const ast::TypeNode* node,
                                    const std::set<std::string_view>& names);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_SYNTAX_QUERIES_HPP
