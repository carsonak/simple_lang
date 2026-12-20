/// @file
/// @brief How the AST printer writes expressions.

#include "ast_printer_impl.hpp"
#include "slang/ast/expressions.hpp"

namespace slang::ast::detail {

void AstPrinter::write_expr(const Expr* expr, int indent)
{
    if (expr == nullptr) {
        out_ << "<null>";
        return;
    }
    std::visit(
        [this, indent](const auto& node) {
            using T = std::decay_t<decltype(node)>;
            if constexpr (std::is_same_v<T, IntLitExpr>) {
                out_ << "(int " << node.raw << ')';
            } else if constexpr (std::is_same_v<T, FloatLitExpr>) {
                out_ << "(float " << node.raw << ')';
            } else if constexpr (std::is_same_v<T, CharLitExpr>) {
                out_ << "(char '" << node.utf8 << "')";
            } else if constexpr (std::is_same_v<T, StringLitExpr>) {
                out_ << "(str \"" << node.value << "\")";
            } else if constexpr (std::is_same_v<T, FormatStringExpr>) {
                out_ << "(fstr";
                for (const auto& part : node.parts) {
                    out_ << ' ';
                    if (!part.is_expr) {
                        out_ << "(text \"" << part.text << "\")";
                    } else {
                        out_ << "(interp ";
                        write_expr(part.expr, indent + 1);
                        if (part.spec.has_value())
                            out_ << " :" << part.spec->raw;
                        out_ << ')';
                    }
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, BoolLitExpr>) {
                out_ << (node.value ? "(bool true)" : "(bool false)");
            } else if constexpr (std::is_same_v<T, IdentExpr>) {
                out_ << "(id " << node.name;
                write_generic_args(node.generic_args, indent);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, SelfExpr>) {
                out_ << (node.is_type ? "(Self)" : "(self)");
            } else if constexpr (std::is_same_v<T, UnaryExpr>) {
                out_ << "(unary " << to_string(node.op) << ' ';
                write_expr(node.operand, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                out_ << "(bin " << to_string(node.op) << ' ';
                write_expr(node.lhs, indent + 1);
                out_ << ' ';
                write_expr(node.rhs, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, CastExpr>) {
                out_ << "(cast ";
                write_expr(node.operand, indent + 1);
                out_ << " as ";
                write_type(node.target_type, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, CallExpr>) {
                out_ << "(call ";
                write_expr(node.callee, indent + 1);
                if (!node.options.empty()) {
                    out_ << " @(";
                    for (std::size_t i = 0; i < node.options.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        out_ << node.options[i].name << ": ";
                        write_expr(node.options[i].value, indent + 1);
                    }
                    out_ << ')';
                }
                for (const Expr* arg : node.args) {
                    out_ << ' ';
                    write_expr(arg, indent + 1);
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, IndexExpr>) {
                out_ << "(index ";
                write_expr(node.target, indent + 1);
                out_ << ' ';
                write_expr(node.index, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, SliceExpr>) {
                out_ << "(slice ";
                write_expr(node.target, indent + 1);
                out_ << ' ';
                if (node.start != nullptr) write_expr(node.start, indent + 1);
                else out_ << "0";
                out_ << "..";
                if (node.end != nullptr) write_expr(node.end, indent + 1);
                else out_ << "len";
                out_ << ')';
            } else if constexpr (std::is_same_v<T, FieldExpr>) {
                out_ << "(field ";
                write_expr(node.target, indent + 1);
                out_ << '.' << node.field;
                write_generic_args(node.generic_args, indent);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, DerefExpr>) {
                out_ << "(deref ";
                write_expr(node.target, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, AddrOfExpr>) {
                out_ << (node.is_mut ? "(addr-mut " : "(addr ");
                write_expr(node.target, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, TryExpr>) {
                out_ << "(try ";
                write_expr(node.target, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, StructLitExpr>) {
                out_ << "(struct-lit";
                if (node.type != nullptr) {
                    out_ << ' ';
                    write_type(node.type, indent + 1);
                }
                for (const auto& f : node.fields) {
                    out_ << " (" << f.name << ' ';
                    write_expr(f.value, indent + 1);
                    out_ << ')';
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, ArrayLitExpr>) {
                out_ << "(array";
                for (const Expr* el : node.elements) {
                    out_ << ' ';
                    write_expr(el, indent + 1);
                }
                if (node.repeat != nullptr) {
                    out_ << " times ";
                    write_expr(node.repeat, indent + 1);
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, TupleLitExpr>) {
                out_ << "(tuple";
                for (const Expr* el : node.elements) {
                    out_ << ' ';
                    write_expr(el, indent + 1);
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, ClosureExpr>) {
                out_ << "(closure [";
                for (std::size_t i = 0; i < node.captures.size(); ++i) {
                    if (i > 0) out_ << ' ';
                    write_expr(node.captures[i].value, indent + 1);
                }
                out_ << "] ";
                write_params(node.params, indent + 1);
                if (node.ret_type != nullptr) {
                    out_ << " -> ";
                    write_type(node.ret_type, indent + 1);
                }
                out_ << ' ';
                write_block(node.body, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, IfExpr>) {
                out_ << "(if";
                if (!node.label.empty()) out_ << " :" << node.label;
                for (const auto& br : node.branches) {
                    newline(indent + 1);
                    out_ << "(branch ";
                    if (br.is_pattern_branch) {
                        out_ << (br.is_mut ? "var " : "const ");
                        write_pattern(br.pattern);
                        out_ << " = ";
                        write_expr(br.scrutinee, indent + 2);
                    } else {
                        write_expr(br.condition, indent + 2);
                    }
                    out_ << ' ';
                    write_block(br.body, indent + 2);
                    out_ << ')';
                }
                if (node.else_block != nullptr) {
                    newline(indent + 1);
                    out_ << "(else ";
                    write_block(node.else_block, indent + 2);
                    out_ << ')';
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, MatchExpr>) {
                out_ << "(match";
                if (!node.label.empty()) out_ << " :" << node.label;
                out_ << ' ';
                write_expr(node.scrutinee, indent + 1);
                for (const auto& arm : node.arms) {
                    newline(indent + 1);
                    out_ << "(arm ";
                    write_pattern(arm.pattern);
                    out_ << " => ";
                    if (arm.block_body != nullptr)
                        write_block(arm.block_body, indent + 2);
                    else
                        write_expr(arm.expr_body, indent + 2);
                    out_ << ')';
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, SelectExpr>) {
                out_ << "(select";
                for (const auto& arm : node.arms) {
                    newline(indent + 1);
                    out_ << "(select-arm ";
                    if (arm.kind == SelectArmKind::Default) {
                        out_ << "_ ";
                    } else if (arm.kind == SelectArmKind::Recv) {
                        out_ << arm.recv_name;
                        if (!arm.ok_name.empty())
                            out_ << ", " << arm.ok_name;
                        out_ << " <- ";
                        write_expr(arm.chan, indent + 2);
                        out_ << ' ';
                    } else {
                        write_expr(arm.chan, indent + 2);
                        out_ << " <- ";
                        write_expr(arm.send_val, indent + 2);
                        out_ << ' ';
                    }
                    write_block(arm.body, indent + 2);
                    out_ << ')';
                }
                out_ << ')';
            } else if constexpr (std::is_same_v<T, BlockExpr>) {
                out_ << "(block-expr";
                if (!node.label.empty()) out_ << " :" << node.label;
                out_ << ' ';
                write_block(node.block, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, RegionExpr>) {
                out_ << "(region";
                if (!node.label.empty()) out_ << " :" << node.label;
                if (!node.name.empty()) out_ << ' ' << node.name;
                if (node.cap != nullptr) {
                    out_ << " (cap ";
                    write_expr(node.cap, indent + 1);
                    out_ << ')';
                }
                out_ << ' ';
                write_block(node.body, indent + 1);
                out_ << ')';
            } else if constexpr (std::is_same_v<T, NamedArgExpr>) {
                out_ << node.name << ": ";
                write_expr(node.value, indent + 1);
            } else if constexpr (std::is_same_v<T, ErrorExpr>) {
                out_ << "(error-expr)";
            }
        },
        expr->kind);
}

} // namespace slang::ast::detail
