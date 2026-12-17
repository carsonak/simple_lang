/// @file
/// @brief Implementation of AST operator formatting and deterministic AST pretty-printer.

#include "slang/ast/ast_printer.hpp"

#include <sstream>
#include <type_traits>

namespace slang::ast {

std::string_view to_string(UnaryOp op) noexcept
{
    switch (op) {
    case UnaryOp::Neg: return "-";
    case UnaryOp::Pos: return "+";
    case UnaryOp::BitNot: return "~";
    case UnaryOp::Not: return "not";
    case UnaryOp::Cor: return "cor";
    case UnaryOp::Wait: return "wait";
    case UnaryOp::Move: return "move";
    case UnaryOp::ChanRecv: return "<-";
    }
    return "?";
}

std::string_view to_string(BinaryOp op) noexcept
{
    switch (op) {
    case BinaryOp::Or: return "or";
    case BinaryOp::And: return "and";
    case BinaryOp::Eq: return "==";
    case BinaryOp::Ne: return "!=";
    case BinaryOp::Lt: return "<";
    case BinaryOp::Le: return "<=";
    case BinaryOp::Gt: return ">";
    case BinaryOp::Ge: return ">=";
    case BinaryOp::BitOr: return "|";
    case BinaryOp::BitXor: return "^";
    case BinaryOp::BitAnd: return "&";
    case BinaryOp::Shl: return "<<";
    case BinaryOp::Shr: return ">>";
    case BinaryOp::Add: return "+";
    case BinaryOp::Sub: return "-";
    case BinaryOp::Mul: return "*";
    case BinaryOp::Div: return "/";
    case BinaryOp::Mod: return "%";
    case BinaryOp::Pow: return "**";
    }
    return "?";
}

std::string_view to_string(AssignOp op) noexcept
{
    switch (op) {
    case AssignOp::Assign: return "=";
    case AssignOp::AddAssign: return "+=";
    case AssignOp::SubAssign: return "-=";
    case AssignOp::MulAssign: return "*=";
    case AssignOp::DivAssign: return "/=";
    case AssignOp::ModAssign: return "%=";
    case AssignOp::PowAssign: return "**=";
    case AssignOp::AndAssign: return "&=";
    case AssignOp::OrAssign: return "|=";
    case AssignOp::XorAssign: return "^=";
    case AssignOp::ShlAssign: return "<<=";
    case AssignOp::ShrAssign: return ">>=";
    }
    return "?=";
}

namespace {

/// @brief Recursive indented printer helper for AST nodes.
class AstPrinter {
public:
    explicit AstPrinter(std::ostream& out) noexcept : out_(out) {}

    void write_program(const Program& prog)
    {
        out_ << "(program";
        for (const auto& imp : prog.imports) {
            newline(1);
            out_ << "(import ";
            write_path(imp.path);
            if (!imp.alias.empty())
                out_ << " as " << imp.alias;
            out_ << ')';
        }
        for (const Item* item : prog.items) {
            newline(1);
            write_item(*item, 1);
        }
        out_ << ")\n";
    }

    void write_expr(const Expr* expr, int indent)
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
                } else if constexpr (std::is_same_v<T, SpreadExpr>) {
                    out_ << "...";
                    write_expr(node.value, indent + 1);
                } else if constexpr (std::is_same_v<T, ErrorExpr>) {
                    out_ << "(error-expr)";
                }
            },
            expr->kind);
    }

private:
    void newline(int indent)
    {
        out_ << '\n';
        for (int i = 0; i < indent * 2; ++i)
            out_ << ' ';
    }

    void write_path(std::span<const std::string_view> path)
    {
        for (std::size_t i = 0; i < path.size(); ++i) {
            if (i > 0) out_ << '.';
            out_ << path[i];
        }
    }

    void write_generic_args(std::span<const TypeNode*> args, int indent)
    {
        if (args.empty())
            return;
        out_ << "![";
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (i > 0) out_ << ", ";
            write_type(args[i], indent);
        }
        out_ << ']';
    }

    void write_generic_params(std::span<const GenericParam> params, int indent)
    {
        if (params.empty())
            return;
        out_ << "![";
        for (std::size_t i = 0; i < params.size(); ++i) {
            if (i > 0) out_ << ", ";
            out_ << params[i].name;
            if (!params[i].bounds.empty()) {
                out_ << ": ";
                for (std::size_t b = 0; b < params[i].bounds.size(); ++b) {
                    if (b > 0) out_ << " + ";
                    write_type(params[i].bounds[b], indent);
                }
            }
        }
        out_ << ']';
    }

    void write_type(const TypeNode* ty, int indent)
    {
        if (ty == nullptr) {
            out_ << "void";
            return;
        }
        std::visit(
            [this, indent](const auto& node) {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, NamedType>) {
                    write_path(node.path);
                    write_generic_args(node.generic_args, indent);
                } else if constexpr (std::is_same_v<T, PointerType>) {
                    out_ << (node.is_mut ? "*mut " : "*");
                    write_type(node.pointee, indent);
                } else if constexpr (std::is_same_v<T, SliceType>) {
                    out_ << (node.is_mut ? "[]mut " : "[]");
                    write_type(node.elem, indent);
                } else if constexpr (std::is_same_v<T, ArrayType>) {
                    out_ << '[';
                    write_expr(node.length, indent);
                    out_ << ']';
                    write_type(node.elem, indent);
                } else if constexpr (std::is_same_v<T, FunType>) {
                    out_ << "fun(";
                    for (std::size_t i = 0; i < node.params.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_type(node.params[i], indent);
                    }
                    out_ << ')';
                    if (node.ret != nullptr) {
                        out_ << " -> ";
                        write_type(node.ret, indent);
                    }
                } else if constexpr (std::is_same_v<T, TupleType>) {
                    out_ << '(';
                    for (std::size_t i = 0; i < node.elems.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_type(node.elems[i], indent);
                    }
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, ErrorType>) {
                    out_ << "<error-type>";
                }
            },
            ty->kind);
    }

    void write_pattern(const Pattern* pat)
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

    void write_params(std::span<const Param> params, int indent)
    {
        out_ << '(';
        for (std::size_t i = 0; i < params.size(); ++i) {
            if (i > 0) out_ << ", ";
            const auto& p = params[i];
            if (p.is_move) out_ << "move ";
            out_ << (p.is_variadic ? "..." : "") << p.name << ": ";
            if (p.is_self) {
                if (p.is_ptr_self)
                    out_ << (p.is_mut_self ? "*mut Self" : "*Self");
                else
                    out_ << "Self";
            } else {
                write_type(p.type, indent);
            }
        }
        out_ << ')';
    }

    void write_block(const BlockStmt* blk, int indent)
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

    void write_stmt(const Stmt* stmt, int indent)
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
                    out_ << ' ';
                    write_expr(node.value, indent + 1);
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

    void write_fun(const FunDecl& fn, int indent)
    {
        out_ << '(';
        if (fn.is_pub) out_ << "pub ";
        out_ << "fun ";
        if (!fn.owner.empty()) {
            out_ << fn.owner;
            write_generic_params(fn.owner_generics, indent);
            out_ << '.';
        }
        out_ << fn.name;
        write_generic_params(fn.generics, indent);
        out_ << ' ';
        write_params(fn.params, indent);
        if (fn.ret_type != nullptr) {
            out_ << " -> ";
            write_type(fn.ret_type, indent);
        }
        if (fn.body != nullptr) {
            newline(indent + 1);
            write_block(fn.body, indent + 1);
        }
        out_ << ')';
    }

    void write_item(const Item& item, int indent)
    {
        std::visit(
            [this, indent](const auto& node) {
                using T = std::decay_t<decltype(node)>;
                if constexpr (std::is_same_v<T, FunDecl>) {
                    write_fun(node, indent);
                } else if constexpr (std::is_same_v<T, StructDecl>) {
                    out_ << '(';
                    if (node.is_pub) out_ << "pub ";
                    if (node.is_packed) out_ << "packed ";
                    out_ << "struct " << node.name;
                    write_generic_params(node.generics, indent);
                    for (const auto& f : node.fields) {
                        newline(indent + 1);
                        out_ << '(';
                        if (f.is_pub) out_ << "pub ";
                        out_ << "field " << f.name << ": ";
                        write_type(f.type, indent + 1);
                        out_ << ')';
                    }
                    for (const FunDecl* m : node.methods) {
                        newline(indent + 1);
                        write_fun(*m, indent + 1);
                    }
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, EnumDecl>) {
                    out_ << '(';
                    if (node.is_pub) out_ << "pub ";
                    out_ << "enum " << node.name;
                    write_generic_params(node.generics, indent);
                    for (const auto& v : node.variants) {
                        newline(indent + 1);
                        out_ << "(variant " << v.name;
                        for (const TypeNode* ft : v.fields) {
                            out_ << ' ';
                            write_type(ft, indent + 1);
                        }
                        out_ << ')';
                    }
                    for (const FunDecl* m : node.methods) {
                        newline(indent + 1);
                        write_fun(*m, indent + 1);
                    }
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, InterfaceDecl>) {
                    out_ << '(';
                    if (node.is_pub) out_ << "pub ";
                    out_ << "interface " << node.name;
                    write_generic_params(node.generics, indent);
                    for (const FunDecl* m : node.methods) {
                        newline(indent + 1);
                        write_fun(*m, indent + 1);
                    }
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, TypeAliasDecl>) {
                    out_ << '(';
                    if (node.is_pub) out_ << "pub ";
                    out_ << "type " << node.name;
                    write_generic_params(node.generics, indent);
                    out_ << " = ";
                    write_type(node.target, indent);
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, ConstDecl>) {
                    out_ << '(';
                    if (node.is_pub) out_ << "pub ";
                    out_ << "const " << node.name;
                    if (node.type != nullptr) {
                        out_ << ": ";
                        write_type(node.type, indent);
                    }
                    out_ << ' ';
                    write_expr(node.init, indent + 1);
                    out_ << ')';
                }
            },
            item.kind);
    }

    std::ostream& out_;
};

} // namespace

void print_ast(const Program& program, std::ostream& out)
{
    AstPrinter printer(out);
    printer.write_program(program);
}

std::string format_ast(const Program& program)
{
    std::ostringstream os;
    print_ast(program, os);
    return os.str();
}

std::string format_expr(const Expr* expr)
{
    std::ostringstream os;
    AstPrinter printer(os);
    printer.write_expr(expr, 0);
    return os.str();
}

} // namespace slang::ast
