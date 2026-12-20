/// @file
/// @brief Implementation of AST operator formatting and deterministic AST pretty-printer.

#include "slang/ast/ast_printer.hpp"
#include "ast_printer_impl.hpp"

#include <sstream>
#include <type_traits>
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"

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
    case BinaryOp::Order: return "<=>";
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

namespace detail {

void AstPrinter::write_program(const Program& prog)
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

void AstPrinter::newline(int indent)
{
    out_ << '\n';
    for (int i = 0; i < indent * 2; ++i)
        out_ << ' ';
}

void AstPrinter::write_path(std::span<const std::string_view> path)
{
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (i > 0) out_ << '.';
        out_ << path[i];
    }
}

void AstPrinter::write_generic_args(std::span<const TypeNode*> args, int indent)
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

void AstPrinter::write_generic_params(std::span<const GenericParam> params, int indent)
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

void AstPrinter::write_type(const TypeNode* ty, int indent)
{
    if (ty == nullptr) {
        out_ << "()";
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
            } else if constexpr (std::is_same_v<T, LengthArg>) {
                write_expr(node.value, indent);
            } else if constexpr (std::is_same_v<T, ErrorType>) {
                out_ << "<error-type>";
            }
        },
        ty->kind);
}

void AstPrinter::write_params(std::span<const Param> params, int indent)
{
    out_ << '(';
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i > 0) out_ << ", ";
        const auto& p = params[i];
        if (p.is_move) out_ << "move ";
        out_ << p.name << ": ";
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

void AstPrinter::write_fun(const FunDecl& fn, int indent)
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

void AstPrinter::write_item(const Item& item, int indent)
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

} // namespace detail

using detail::AstPrinter;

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
