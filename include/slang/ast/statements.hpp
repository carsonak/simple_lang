/// @file
/// @brief AST statement node definitions.

#ifndef SLANG_AST_STATEMENTS_HPP
#define SLANG_AST_STATEMENTS_HPP

#include <span>
#include <string_view>
#include <variant>

#include "slang/ast/fwd.hpp"
#include "slang/ast/operators.hpp"
#include "slang/source/source_buffer.hpp"

namespace slang::ast {

/// @brief Block of zero or more ordered statements (`{ ... }`).
struct BlockStmt {
    std::string_view label;       ///< Optional leading `:label`.
    std::span<const Stmt*> stmts; ///< Statements executed in order.
    source::SourceSpan span;      ///< Source span from `{` to `}`.
};

/// @brief Local immutable `const` or mutable `var` declaration.
struct VarDeclStmt {
    bool is_const = false;          ///< `true` for `const`, `false` for `var`.
    std::string_view name;          ///< Binding identifier (empty for tuple destructuring).
    std::span<std::string_view> tuple_names; ///< Non-empty for `const (a, b) = expr;`.
    const TypeNode* type = nullptr; ///< Optional explicit type annotation.
    const Expr* init = nullptr;     ///< Initializer expression (may be `nullptr` for zero-init).
};

/// @brief Assignment or compound-assignment statement (`lhs += rhs;`).
struct AssignStmt {
    AssignOp op = AssignOp::Assign; ///< Assignment operator.
    const Expr* target = nullptr;   ///< Assignable lvalue target.
    const Expr* value = nullptr;    ///< Right-hand value expression.
};

/// @brief Channel send statement (`ch <- expr;`).
struct ChannelSendStmt {
    const Expr* channel = nullptr; ///< Destination channel expression.
    const Expr* value = nullptr;   ///< Value sent into the channel.
};

/// @brief Infinite `for { ... }` header clause.
struct ForInfinite {};

/// @brief Condition-only `for cond { ... }` header clause.
struct ForCondition {
    const Expr* condition = nullptr; ///< Loop continuation condition.
};

/// @brief Range/iterator/channel `for item <- expr` or `for idx, item <- expr` clause.
struct ForRange {
    std::string_view index_var;      ///< Optional index binding (empty if single-variable form).
    std::string_view item_var;       ///< Element binding identifier.
    const Expr* iterable = nullptr;  ///< Iterable slice, array, or channel expression, or the start of a range.
    const Expr* end = nullptr;       ///< Exclusive end in `start..end`, else null.
    const Expr* step = nullptr;      ///< Step in `(start..end).by(step)`, else null.
    source::SourceSpan index_span{}; ///< Where `index_var` is written.
    source::SourceSpan item_span{};  ///< Where `item_var` is written.
};

/// @brief C-style 3-clause `for init; cond; post { ... }` header clause.
struct ForThreeClause {
    const Stmt* init = nullptr;      ///< Initializer (`VarDeclStmt`, `AssignStmt`, or `ExprStmt`).
    const Expr* condition = nullptr; ///< Optional loop condition.
    const Stmt* post = nullptr;      ///< Optional post-iteration step (`AssignStmt` or `ExprStmt`).
};

/// @brief Unified `for` loop statement supporting optional `:label`, `then`, and `finally`.
struct ForStmt {
    /// @brief Variant type enumerating the four unified `for` loop header clauses.
    using Clause =
        std::variant<ForInfinite, ForCondition, ForRange, ForThreeClause>;

    std::string_view label;                ///< Optional leading `:label`.
    Clause clause;                         ///< Loop header variant.
    const BlockStmt* body = nullptr;       ///< Loop body block.
    const BlockStmt* then_block = nullptr; ///< Optional `then { ... }` block (runs on normal exit).
    const BlockStmt* finally_block = nullptr; ///< Optional `finally { ... }` block (always runs).
};

/// @brief `return expr?;` statement.
struct ReturnStmt {
    const Expr* value = nullptr; ///< Optional return value expression.
};

/// @brief `break :label? expr?;` statement.
struct BreakStmt {
    std::string_view label;      ///< Optional target `:label`.
    const Expr* value = nullptr; ///< Optional break value expression.
};

/// @brief `continue :label?;` statement.
struct ContinueStmt {
    std::string_view label; ///< Optional target `:label`.
};

/// @brief `yield :label? expr;` statement producing a block/expression value.
struct YieldStmt {
    std::string_view label;      ///< Optional target `:label`.
    const Expr* value = nullptr; ///< Yielded value expression.
};

/// @brief Expression statement (`expr;` or block-terminated expression).
struct ExprStmt {
    const Expr* expr = nullptr; ///< Underlying expression.
};

/// @brief Placeholder statement emitted on syntax error recovery.
struct ErrorStmt {};

/// @brief Variant wrapper for all AST statements anchored to a SourceSpan.
struct Stmt {
    /// @brief Variant type enumerating all AST statement kinds.
    using Kind = std::variant<VarDeclStmt, AssignStmt, ChannelSendStmt, ForStmt,
                              ReturnStmt, BreakStmt, ContinueStmt, YieldStmt,
                              ExprStmt, BlockStmt, ErrorStmt>;

    source::SourceSpan span; ///< Source span covering this statement.
    Kind kind;               ///< Concrete statement variant.
};

} // namespace slang::ast

#endif // SLANG_AST_STATEMENTS_HPP
