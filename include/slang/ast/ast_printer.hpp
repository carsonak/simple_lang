/// @file
/// @brief Deterministic human-readable AST pretty-printer (`slangc dump ast`).

#ifndef SLANG_AST_AST_PRINTER_HPP
#define SLANG_AST_AST_PRINTER_HPP

#include "slang/ast/fwd.hpp"

#include <ostream>
#include <string>

namespace slang::ast {

/// @brief Writes a deterministic, indented textual representation of @p program to @p out.
/// @param program Parsed AST root to render.
/// @param out Destination output stream.
void print_ast(const Program& program, std::ostream& out);

/// @brief Formats @p program into a deterministic AST string.
/// @param program Parsed AST root to render.
/// @return Multi-line textual AST dump.
[[nodiscard]] std::string format_ast(const Program& program);

/// @brief Formats a single expression node for tests and diagnostics.
/// @param expr Expression node to render (may be `nullptr`).
/// @return Single- or multi-line textual expression dump.
[[nodiscard]] std::string format_expr(const Expr* expr);

} // namespace slang::ast

#endif // SLANG_AST_AST_PRINTER_HPP
