/// @file
/// @brief The AST printer class, shared by `ast_printer*.cpp`.

#ifndef SLANG_AST_AST_PRINTER_IMPL_HPP
#define SLANG_AST_AST_PRINTER_IMPL_HPP

#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/patterns.hpp"
#include "slang/ast/statements.hpp"
#include "slang/ast/types.hpp"
#include <ostream>
#include <span>
#include <string_view>

namespace slang::ast::detail {

/// @brief Recursive indented printer helper for AST nodes.
class AstPrinter {
public:
    /// @brief Makes a printer that writes to @p out.
    /// @param out Stream to write to.
    explicit AstPrinter(std::ostream& out) noexcept : out_(out) {}

    /// @brief Writes a whole program: its imports, then its items.
    /// @param prog The program.
    void write_program(const Program& prog);

    /// @brief Writes an expression as an s-expression.
    /// @param expr The expression.
    /// @param indent Indentation depth.
    void write_expr(const Expr* expr, int indent);
    /// @brief Formats an `if` expression.
    /// @param node Expression node.
    /// @param indent Current indentation level.
    void write_if_expr(const IfExpr& node, int indent);
    /// @brief Formats a `match` expression.
    /// @param node Expression node.
    /// @param indent Current indentation level.
    void write_match_expr(const MatchExpr& node, int indent);
    /// @brief Formats a `select` expression.
    /// @param node Expression node.
    /// @param indent Current indentation level.
    void write_select_expr(const SelectExpr& node, int indent);

private:
    /// @brief Starts a new line, indented by @p indent steps.
    /// @param indent Indentation depth.
    void newline(int indent);

    /// @brief Writes a dotted module path.
    /// @param path The path.
    void write_path(std::span<const std::string_view> path);

    /// @brief Writes the type arguments of a use, if there are any.
    /// @param args The arguments.
    /// @param indent Indentation depth.
    void write_generic_args(std::span<const TypeNode*> args, int indent);

    /// @brief Writes the type parameters of a declaration, if there are any.
    /// @param params The parameters.
    /// @param indent Indentation depth.
    void write_generic_params(std::span<const GenericParam> params, int indent);

    /// @brief Writes a written type.
    /// @param ty The type.
    /// @param indent Indentation depth.
    void write_type(const TypeNode* ty, int indent);

    /// @brief Writes a pattern of a `match` or `if const`.
    /// @param pat The pattern.
    void write_pattern(const Pattern* pat);

    /// @brief Writes the parameters of a function.
    /// @param params The parameters.
    /// @param indent Indentation depth.
    void write_params(std::span<const Param> params, int indent);

    /// @brief Writes a block and its statements.
    /// @param blk The block.
    /// @param indent Indentation depth.
    void write_block(const BlockStmt* blk, int indent);

    /// @brief Writes a statement.
    /// @param stmt The statement.
    /// @param indent Indentation depth.
    void write_stmt(const Stmt* stmt, int indent);

    /// @brief Writes a function declaration.
    /// @param fn The function.
    /// @param indent Indentation depth.
    void write_fun(const FunDecl& fn, int indent);

    /// @brief Writes a top-level item.
    /// @param item The item.
    /// @param indent Indentation depth.
    void write_item(const Item& item, int indent);

    std::ostream& out_; ///< Where the text goes.
};

} // namespace slang::ast::detail

#endif // SLANG_AST_AST_PRINTER_IMPL_HPP
