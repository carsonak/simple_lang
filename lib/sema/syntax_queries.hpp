/// @file
/// @brief Questions about syntax that need no state of the analyzer.

#ifndef SLANG_LIB_SEMA_SYNTAX_QUERIES_HPP
#define SLANG_LIB_SEMA_SYNTAX_QUERIES_HPP

#include "analyzer_types.hpp"
#include "slang/ast/fwd.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>

namespace slang::sema {

/// @brief Returns the module part of a canonical name (`a.b.T` -> `a.b`).
/// @param canonical Canonical name of a declaration.
/// @return The module, or an empty string for a name without one.
[[nodiscard]] std::string module_prefix_of(std::string_view canonical);

/// @brief Returns whether a declaration has a mark such as `@[cell]`.
/// @param marks Marks of the declaration.
/// @param name Name of the mark.
/// @return `true` when it is there.
[[nodiscard]] bool has_mark(std::span<const ast::Attribute> marks,
                            std::string_view name);

/// @brief Reads `@[coroutines(any)]` or `@[coroutines(one)]`.
/// @param decl The struct.
/// @return What the mark says; `ByFields` without one.
[[nodiscard]] hir::CoroutineUse coroutine_use(const ast::StructDecl& decl);

/// @brief Returns the built-in bound that @p name stands for.
/// @param name Name of a bound, with or without `std.core.`.
/// @return The bound, or `std::nullopt` when @p name is not built in.
[[nodiscard]] std::optional<Bound::Kind> builtin_bound(std::string_view name);

/// @brief Returns whether the compiler itself defines a type of this name.
/// @param name Name of a type.
/// @return `true` for numbers, `str`, `String`, `Task`, and the like.
[[nodiscard]] bool is_builtin_type_name(std::string_view name);

/// @brief Returns whether @p e is a number literal, possibly negated.
/// @param e Expression to look at.
/// @return `true` for an integer or float literal, or the negation of one.
[[nodiscard]] bool is_number_literal(const ast::Expr* e);

/// @brief Tells whether an expression is written only of literals and
///        operators, such as `true` or `1 > 2`; a named constant is not.
/// @param e Expression to look at; may be null.
/// @return `true` when its value cannot depend on anything.
[[nodiscard]] bool is_written_constant(const ast::Expr* e);

/// @brief Returns whether a default uses a name of the function's parameters.
/// @param decl The function.
/// @param index The parameter with the default, or without one.
/// @return `true` also when something inside the default hides the parameter.
[[nodiscard]] bool default_reads_params(const ast::FunDecl& decl,
                                        std::size_t index);

/// @brief Explains why a default cannot use a parameter.
/// @param later The parameter with the default, and those after it.
/// @param used One of them.
/// @return A sentence for a message.
[[nodiscard]] std::string why_unusable(std::span<const ast::Param> later,
                                       const ast::Param& used);

/// @brief Tells whether all references in a type come from type parameters.
///
/// A generic body cannot make a `T` out of an address. So what it returns as such
/// a type was a `T` before, in one of its arguments.
/// @param node Type as written; null for none.
/// @param params Type parameters by name.
/// @return `true` for `T`, `Option![T]`, and `(T, i64)`; `false` for `*T` and for
///         types that could hide a reference.
[[nodiscard]] bool is_made_of_params(const ast::TypeNode* node,
                                     const std::map<std::string, hir::TypeId>& params);

/// @brief Returns whether @p node mentions any of the type parameters in @p names.
/// @param node Type annotation, searched with everything nested in it.
/// @param names Names of the type parameters.
/// @return `true` when at least one of them appears.
[[nodiscard]] bool mentions_generic(const ast::TypeNode* node,
                                    const std::set<std::string_view>& names);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_SYNTAX_QUERIES_HPP
