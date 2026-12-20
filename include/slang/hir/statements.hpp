/// @file
/// @brief Typed HIR statement and block node definitions.

#ifndef SLANG_HIR_STATEMENTS_HPP
#define SLANG_HIR_STATEMENTS_HPP

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "slang/ast/operators.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

namespace slang::hir {

/// @brief Typed local variable initialization statement.
struct HirLocalInit {
    LocalId local_id = 0;          ///< Target local slot.
    std::unique_ptr<HirExpr> init; ///< Initializer expression.
};

/// @brief Typed assignment or compound assignment statement.
struct HirAssign {
    ast::AssignOp op = ast::AssignOp::Assign; ///< Assignment operator.
    std::unique_ptr<HirExpr> target;          ///< Assignable lvalue.
    std::unique_ptr<HirExpr> value;           ///< Right-hand value.
};

/// @brief Typed channel send statement (`ch <- value;`).
struct HirChanSend {
    std::unique_ptr<HirExpr> channel; ///< Destination `Chan![T]` expression.
    std::unique_ptr<HirExpr> value;   ///< Sent value.
};

/// @brief Typed unified `for` loop (supports infinite, condition, 3-clause, range/channel `<-`, `then`, `finally`).
struct HirFor {
    /// @brief Classification of the four unified `for` loop header modes.
    enum class Mode : std::uint8_t {
        Infinite,    ///< `for { ... }`
        Condition,   ///< `for cond { ... }`
        ThreeClause, ///< `for init; cond; post { ... }`
        Range,       ///< `for [idx,] item <- iterable { ... }`
    };

    std::string label;                        ///< Optional `:label`.
    Mode mode = Mode::Infinite;               ///< Loop header kind.
    std::unique_ptr<HirStmt> init;            ///< Optional 3-clause init statement.
    bool init_lasts = false;                  ///< Temporaries of `init` live until the loop is over.
    std::unique_ptr<HirExpr> condition;       ///< Optional loop condition.
    std::unique_ptr<HirStmt> post;            ///< Optional 3-clause post statement.
    std::optional<LocalId> index_local;       ///< Range loop index local slot.
    std::optional<LocalId> item_local;        ///< Range loop element local slot.
    std::unique_ptr<HirExpr> iterable;        ///< Range loop iterable/channel expression, or the start of `start..end`.
    std::unique_ptr<HirExpr> range_end;       ///< Exclusive end of `start..end`, else null.
    std::unique_ptr<HirExpr> range_step;      ///< Step of `(start..end).by(step)`, else null.
    bool iterable_is_channel = false;         ///< `true` when iterating over `Chan![T]`.
    std::unique_ptr<HirBlock> body;           ///< Loop body block.
    std::unique_ptr<HirBlock> then_block;     ///< Optional `then` block (normal completion only).
    std::unique_ptr<HirBlock> finally_block;  ///< Optional `finally` block (all exit paths).
};

/// @brief Typed `return` statement.
struct HirReturn {
    std::unique_ptr<HirExpr> value; ///< Optional return value.
};

/// @brief Typed `break` statement.
struct HirBreak {
    std::string label;              ///< Optional target `:label`.
    std::unique_ptr<HirExpr> value; ///< Optional break value.
};

/// @brief Typed `continue` statement.
struct HirContinue {
    std::string label; ///< Optional target `:label`.
};

/// @brief Typed `yield` statement producing a block/expression value.
struct HirYield {
    std::string label = {};         ///< Optional target `:label`.
    std::unique_ptr<HirExpr> value; ///< Yielded value.
};

/// @brief Typed expression statement.
struct HirExprStmt {
    std::unique_ptr<HirExpr> expr; ///< Underlying expression.
};

/// @brief Ordered block of typed HIR statements.
/// @note Leaving the block by any path destroys the owned locals it initialized,
///       newest first. Codegen derives this from `HirLocal::needs_drop`.
struct HirBlock {
    std::string label;                             ///< Optional `:label`.
    std::vector<std::unique_ptr<HirStmt>> stmts;   ///< Statements executed in sequence.
    source::SourceSpan span;                       ///< Source span.
    bool is_scope = true; ///< `false` when the statements' locals belong to the enclosing block.
};

/// @brief Variant wrapper for all typed HIR statements.
struct HirStmt {
    /// @brief Variant type enumerating all typed HIR statement kinds.
    using Kind = std::variant<HirLocalInit, HirAssign, HirChanSend, HirFor,
                              HirReturn, HirBreak, HirContinue, HirYield,
                              HirExprStmt, HirBlock>;

    source::SourceSpan span; ///< Source span.
    Kind kind;               ///< Concrete statement variant.
};

} // namespace slang::hir

#endif // SLANG_HIR_STATEMENTS_HPP
