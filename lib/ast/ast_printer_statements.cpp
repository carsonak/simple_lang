/// @file
/// @brief How the AST printer writes statements, blocks and patterns.

#include "ast_printer_impl.hpp"
#include "slang/ast/patterns.hpp"
#include "slang/ast/statements.hpp"

namespace slang::ast::detail {

void AstPrinter::write_pattern(const Pattern* pat)
{
    if (pat == nullptr) {
        out_ << "<null-pat>";
        return;
    }
    std::visit(
        [this](const auto& node) {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, WildcardPattern>) {
                out_ << '_';
            } else if constexpr (std::is_same_v<T, IntPattern>) {
                out_ << node.raw;
            } else if constexpr (std::is_same_v<T, CharPattern>) {
                out_ << '\'' << node.utf8 << '\'';
            } else if constexpr (std::is_same_v<T, StringPattern>) {
                out_ << '"' << node.value << '"';
            } else if constexpr (std::is_same_v<T, BoolPattern>) {
                out_ << (node.value ? "true" : "false");
            } else if constexpr (std::is_same_v<T, PathPattern>) {
                write_path(node.path);
                if (node.has_parens) {
                    out_ << '(';
                    for (std::size_t i = 0; i < node.subpatterns.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_pattern(node.subpatterns[i]);
                    }
                    out_ << ')';
                }
            } else if constexpr (std::is_same_v<T, TypePattern>) {
                out_ << node.binding << ": ";
                write_type(node.type, 0);
            }
        },
        pat->kind);
}

void AstPrinter::write_block(const BlockStmt* blk, int indent)
{
    if (blk == nullptr) {
        out_ << "(block)";
        return;
    }
    out_ << "(block";
    if (!blk->label.empty())
        out_ << " :" << blk->label;
    for (const Stmt* s : blk->stmts) {
        newline(indent + 1);
        write_stmt(s, indent + 1);
    }
    out_ << ')';
}

void AstPrinter::write_stmt(const Stmt* stmt, int indent)
{
    if (stmt == nullptr) {
        out_ << "<null-stmt>";
        return;
    }
    std::visit(
        [this, indent](const auto& node) {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, VarDeclStmt>) {
                out_ << (node.is_const ? "(const " : "(var ");
                if (!node.tuple_names.empty()) {
                    out_ << '(';
                    for (std::size_t i = 0; i < node.tuple_names.size(); ++i) {
                        if (i > 0) out_ << ' ';
                        out_ << node.tuple_names[i];
                    }
                    out_ << ')';
                } else {
                    out_ << node.name;
                }
                if (node.type != nullptr) {
                    out_ << ": ";
                    write_type(node.type, indent);
                }
                if (node.init != nullptr) {
                    out_ << ' ';
                    write_expr(node.init, indent + 1);
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, AssignStmt>) {
                out_ << "(assign " << to_string(node.op) << ' ';
                write_expr(node.target, indent + 1);
                out_ << ' ';
                write_expr(node.value, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, ChannelSendStmt>) {
                out_ << "(chan-send ";
                write_expr(node.channel, indent + 1);
                out_ << ' ';
                write_expr(node.value, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, ForStmt>) {
                out_ << "(for";
                if (!node.label.empty()) out_ << " :" << node.label;
                std::visit(
                    [this, indent](const auto& cl) {
                        using C = std::decay_t<decltype(cl)>;
                        if constexpr (std::is_same_v<C, ForInfinite>) {
                            out_ << " (infinite)";
                        } else if constexpr (std::is_same_v<C, ForCondition>) {
                            out_ << " (cond ";
                            write_expr(cl.condition, indent + 1);
                            out_ << ')';
                        } else if constexpr (std::is_same_v<C, ForRange>) {
                            out_ << " (range ";
                            if (!cl.index_var.empty())
                                out_ << cl.index_var << ", ";
                            out_ << cl.item_var << " <- ";
                            write_expr(cl.iterable, indent + 1);
                            if (cl.end != nullptr) {
                                out_ << " .. ";
                                write_expr(cl.end, indent + 1);
                            }
                            out_ << ')';
                        } else if constexpr (std::is_same_v<C, ForThreeClause>) {
                            out_ << " (3clause ";
                            if (cl.init != nullptr)
                                write_stmt(cl.init, indent + 1);
                            else
                                out_ << '_';
                            out_ << "; ";
                            if (cl.condition != nullptr)
                                write_expr(cl.condition, indent + 1);
                            else
                                out_ << '_';
                            out_ << "; ";
                            if (cl.post != nullptr)
                                write_stmt(cl.post, indent + 1);
                            else
                                out_ << '_';
                            out_ << ')';
                        }
                    },
                    node.clause);
                newline(indent + 1);
                write_block(node.body, indent + 1);
                if (node.then_block != nullptr) {
                    newline(indent + 1);
                    out_ << "(then ";
                    write_block(node.then_block, indent + 2);
                    out_ << ')';
                }
                if (node.finally_block != nullptr) {
                    newline(indent + 1);
                    out_ << "(finally ";
                    write_block(node.finally_block, indent + 2);
                    out_ << ')';
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, ReturnStmt>) {
                out_ << "(return";
                if (node.value != nullptr) {
                    out_ << ' ';
                    write_expr(node.value, indent + 1);
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, BreakStmt>) {
                out_ << "(break";
                if (!node.label.empty()) out_ << " :" << node.label;
                if (node.value != nullptr) {
                    out_ << ' ';
                    write_expr(node.value, indent + 1);
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, ContinueStmt>) {
                out_ << "(continue";
                if (!node.label.empty()) out_ << " :" << node.label;
                out_ << ')';
            } else if constexpr (std::is_same_v<T, YieldStmt>) {
                out_ << "(yield";
                if (!node.label.empty()) out_ << " :" << node.label;
                if (node.value != nullptr) {
                    out_ << ' ';
                    write_expr(node.value, indent + 1);
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, ExprStmt>) {
                out_ << "(expr-stmt ";
                write_expr(node.expr, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, BlockStmt>) {
                write_block(&node, indent);
            } else if constexpr (std::is_same_v<T, ErrorStmt>) {
                out_ << "(error-stmt)";
            }
        },
        stmt->kind);
}

} // namespace slang::ast::detail
