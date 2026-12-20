/// @file
/// @brief Implementation of the Typed HIR pretty-printer (`slangc dump hir`).

#include "slang/hir/hir_printer.hpp"

#include "slang/hir/drop_info.hpp"

#include <sstream>
#include <type_traits>
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

namespace slang::hir {

namespace {

/// @brief Recursive pretty-printer for Typed HIR modules, functions, statements, and expressions.
class HirPrinter {
public:
    HirPrinter(const HirModule& mod, std::ostream& out) noexcept
        : mod_(mod), out_(out)
    {
    }

    void write_module()
    {
        out_ << "hir module " << mod_.name << " {\n";

        for (const auto& c : mod_.consts) {
            if (is_std_declaration(c.name))
                continue;
            out_ << "  " << (c.is_pub ? "pub " : "") << "const " << c.name
                 << ": " << mod_.types.to_string(c.type) << " = ";
            if (std::holds_alternative<ArrayType>(
                    mod_.types.get(c.type).kind)) {
                out_ << '[';
                for (std::size_t i = 0; i < c.elements.size(); ++i) {
                    out_ << (i == 0 ? "" : ", ");
                    write_const_value(c.elements[i]);
                }
                out_ << ']';
            } else {
                write_const_value(c.value);
            }
            out_ << ";\n";
        }

        for (const auto& s : mod_.structs) {
            if (is_std_declaration(s.name))
                continue;
            out_ << "  " << (s.is_pub ? "pub " : "")
                 << (s.is_packed ? "packed " : "") << "struct " << s.name;
            if (s.implements_drop)
                out_ << " [drop=" << s.drop_fn_name << "]";
            out_ << " { ";
            for (std::size_t i = 0; i < s.fields.size(); ++i) {
                if (i > 0) out_ << ", ";
                out_ << s.fields[i].name << ": "
                     << mod_.types.to_string(s.fields[i].type);
            }
            out_ << " }\n";
        }

        for (const auto& e : mod_.enums) {
            if (is_std_declaration(e.name))
                continue;
            out_ << "  " << (e.is_pub ? "pub " : "") << "enum " << e.name
                 << " { ";
            for (std::size_t i = 0; i < e.variants.size(); ++i) {
                if (i > 0) out_ << ", ";
                out_ << e.variants[i].name << '#' << e.variants[i].tag;
                if (!e.variants[i].payload.empty()) {
                    out_ << '(';
                    for (std::size_t j = 0; j < e.variants[i].payload.size();
                         ++j) {
                        if (j > 0) out_ << ", ";
                        out_ << mod_.types.to_string(e.variants[i].payload[j]);
                    }
                    out_ << ')';
                }
            }
            out_ << " }\n";
        }

        for (const auto& iface : mod_.interfaces) {
            if (is_std_declaration(iface.name))
                continue;
            out_ << "  " << (iface.is_pub ? "pub " : "") << "interface "
                 << iface.name << " { ";
            for (std::size_t i = 0; i < iface.methods.size(); ++i) {
                if (i > 0) out_ << "; ";
                out_ << "fun " << iface.methods[i].name << "(...) -> "
                     << mod_.types.to_string(iface.methods[i].ret);
            }
            out_ << " }\n";
        }

        for (const auto& fn : mod_.functions) {
            if (is_std_declaration(fn.name))
                continue;
            cur_fn_ = &fn;
            out_ << "  " << (fn.is_pub ? "pub " : "") << "fun " << fn.name
                 << '(';
            for (std::size_t i = 0; i < fn.params.size(); ++i) {
                if (i > 0) out_ << ", ";
                const auto& loc = fn.locals[fn.params[i]];
                out_ << '%' << loc.id << ':' << loc.name << ": "
                     << mod_.types.to_string(loc.type);
            }
            out_ << ") -> " << mod_.types.to_string(fn.ret_type);
            if (fn.allocates) out_ << " [allocates]";
            if (fn.is_suspending) out_ << " [dual=$sync/$coro]";
            if (fn.is_monomorphized) out_ << " [mono]";
            out_ << " ";
            if (fn.body != nullptr)
                write_block(*fn.body, 2);
            out_ << '\n';
        }

        out_ << "}\n";
    }

private:
    void indent(int depth)
    {
        for (int i = 0; i < depth; ++i)
            out_ << "  ";
    }

    void write_const_value(const ConstValue& val)
    {
        std::visit(
            [this](const auto& v) {
                using T = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<T, std::monostate>) out_ << "<unfolded>";
                else if constexpr (std::is_same_v<T, BigInt>) out_ << v.to_string();
                else if constexpr (std::is_same_v<T, double>) out_ << v;
                else if constexpr (std::is_same_v<T, bool>) out_ << (v ? "true" : "false");
                else if constexpr (std::is_same_v<T, std::uint32_t>) out_ << "char(" << v << ')';
                else if constexpr (std::is_same_v<T, std::string>) out_ << '"' << v << '"';
            },
            val);
    }

    /// @brief Writes the destruction of local @p id if the binding owns a value.
    void write_drop(LocalId id, int depth)
    {
        if (id >= cur_fn_->locals.size() || !cur_fn_->locals[id].needs_drop)
            return;
        const TypeId type = cur_fn_->locals[id].type;
        indent(depth);
        out_ << "drop %" << id << " : " << mod_.types.to_string(type)
             << " via " << drop_fn_name(mod_, type) << ";\n";
    }

    /// @brief Writes fallthrough drops of the locals @p blk declares, newest first.
    void write_block_drops(const HirBlock& blk, int depth)
    {
        for (std::size_t i = blk.stmts.size(); i > 0; --i) {
            const auto& stmt = blk.stmts[i - 1];
            if (stmt == nullptr)
                continue;
            if (const auto* init = std::get_if<HirLocalInit>(&stmt->kind))
                write_drop(init->local_id, depth);
            else if (const auto* inner = std::get_if<HirBlock>(&stmt->kind);
                     inner != nullptr && !inner->is_scope)
                write_block_drops(*inner, depth);
        }
    }

    void write_block(const HirBlock& blk, int depth)
    {
        out_ << '{';
        if (!blk.label.empty())
            out_ << " :" << blk.label;
        out_ << '\n';
        for (const auto& stmt : blk.stmts) {
            if (stmt != nullptr)
                write_stmt(*stmt, depth + 1);
        }
        if (blk.is_scope)
            write_block_drops(blk, depth + 1);
        if (&blk == cur_fn_->body.get()) {
            for (std::size_t i = cur_fn_->params.size(); i > 0; --i)
                write_drop(cur_fn_->params[i - 1], depth + 1);
        }
        indent(depth);
        out_ << '}';
    }

    void write_stmt(const HirStmt& stmt, int depth)
    {
        std::visit(
            [this, depth](const auto& s) {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, HirLocalInit>) {
                    indent(depth);
                    out_ << "init %" << s.local_id << " = ";
                    write_expr(s.init.get());
                    out_ << ";\n";
                } else if constexpr (std::is_same_v<T, HirAssign>) {
                    indent(depth);
                    write_expr(s.target.get());
                    out_ << ' ' << ast::to_string(s.op) << ' ';
                    write_expr(s.value.get());
                    out_ << ";\n";
                } else if constexpr (std::is_same_v<T, HirChanSend>) {
                    indent(depth);
                    write_expr(s.channel.get());
                    out_ << " <- ";
                    write_expr(s.value.get());
                    out_ << ";\n";
                } else if constexpr (std::is_same_v<T, HirFor>) {
                    indent(depth);
                    if (!s.label.empty()) out_ << ':' << s.label << ' ';
                    out_ << "for ";
                    if (s.mode == HirFor::Mode::Condition && s.condition) {
                        write_expr(s.condition.get());
                        out_ << ' ';
                    } else if (s.mode == HirFor::Mode::Range) {
                        if (s.index_local) out_ << '%' << *s.index_local << ", ";
                        if (s.item_local) out_ << '%' << *s.item_local;
                        out_ << " <- ";
                        write_expr(s.iterable.get());
                        if (s.range_end != nullptr) {
                            out_ << " .. ";
                            write_expr(s.range_end.get());
                        }
                        out_ << ' ';
                    } else if (s.mode == HirFor::Mode::ThreeClause) {
                        out_ << "[3clause] ";
                    }
                    if (s.body) write_block(*s.body, depth);
                    if (s.then_block) {
                        out_ << " then ";
                        write_block(*s.then_block, depth);
                    }
                    if (s.finally_block) {
                        out_ << " finally ";
                        write_block(*s.finally_block, depth);
                    }
                    out_ << '\n';
                } else if constexpr (std::is_same_v<T, HirReturn>) {
                    indent(depth);
                    out_ << "return";
                    if (s.value) {
                        out_ << ' ';
                        write_expr(s.value.get());
                    }
                    out_ << ";\n";
                } else if constexpr (std::is_same_v<T, HirBreak>) {
                    indent(depth);
                    out_ << "break";
                    if (!s.label.empty()) out_ << " :" << s.label;
                    if (s.value) {
                        out_ << ' ';
                        write_expr(s.value.get());
                    }
                    out_ << ";\n";
                } else if constexpr (std::is_same_v<T, HirContinue>) {
                    indent(depth);
                    out_ << "continue";
                    if (!s.label.empty()) out_ << " :" << s.label;
                    out_ << ";\n";
                } else if constexpr (std::is_same_v<T, HirYield>) {
                    indent(depth);
                    out_ << "yield";
                    if (!s.label.empty()) out_ << " :" << s.label;
                    out_ << ' ';
                    write_expr(s.value.get());
                    out_ << ";\n";
                } else if constexpr (std::is_same_v<T, HirExprStmt>) {
                    indent(depth);
                    write_expr(s.expr.get());
                    out_ << ";\n";
                } else if constexpr (std::is_same_v<T, HirBlock>) {
                    indent(depth);
                    write_block(s, depth);
                    out_ << '\n';
                }
            },
            stmt.kind);
    }

    void write_expr(const HirExpr* expr)
    {
        if (expr == nullptr) {
            out_ << "<null>";
            return;
        }
        out_ << '(';
        std::visit(
            [this](const auto& e) {
                using T = std::decay_t<decltype(e)>;
                if constexpr (std::is_same_v<T, HirIntLit>) {
                    out_ << e.value.to_string();
                } else if constexpr (std::is_same_v<T, HirFloatLit>) {
                    out_ << e.value;
                } else if constexpr (std::is_same_v<T, HirCharLit>) {
                    out_ << "char(" << e.codepoint << ')';
                } else if constexpr (std::is_same_v<T, HirStringLit>) {
                    out_ << '"' << e.value << '"';
                } else if constexpr (std::is_same_v<T, HirBoolLit>) {
                    out_ << (e.value ? "true" : "false");
                } else if constexpr (std::is_same_v<T, HirLocalRef>) {
                    if (e.is_move) out_ << "move ";
                    out_ << '%' << e.local_id << ':' << e.name;
                } else if constexpr (std::is_same_v<T, HirArgumentRef>) {
                    out_ << "argument " << e.index << (e.is_lent ? ".&" : "");
                } else if constexpr (std::is_same_v<T, HirGlobalRef>) {
                    out_ << '@' << e.name;
                } else if constexpr (std::is_same_v<T, HirUnary>) {
                    out_ << ast::to_string(e.op) << ' ';
                    write_expr(e.operand.get());
                } else if constexpr (std::is_same_v<T, HirBinary>) {
                    write_expr(e.lhs.get());
                    out_ << ' ' << ast::to_string(e.op) << ' ';
                    write_expr(e.rhs.get());
                } else if constexpr (std::is_same_v<T, HirCast>) {
                    write_expr(e.operand.get());
                    out_ << " as";
                } else if constexpr (std::is_same_v<T, HirCall>) {
                    if (e.is_coro_spawn) out_ << "cor ";
                    if (!e.callee_name.empty()) out_ << '@' << e.callee_name;
                    if (e.callee_name == kInterfaceCall) out_ << '#' << e.interface_method;
                    if (e.callee_name.empty()) write_expr(e.callee_expr.get());
                    if (e.region_override) {
                        out_ << "@(region: ";
                        write_expr(e.region_override.get());
                        out_ << ')';
                    }
                    out_ << '(';
                    for (std::size_t i = 0; i < e.args.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_expr(e.args[i].get());
                    }
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, HirIndex>) {
                    write_expr(e.target.get());
                    out_ << '[';
                    write_expr(e.index.get());
                    out_ << ']';
                } else if constexpr (std::is_same_v<T, HirSlice>) {
                    write_expr(e.target.get());
                    out_ << '[';
                    if (e.start != nullptr) write_expr(e.start.get());
                    out_ << "..";
                    if (e.end != nullptr) write_expr(e.end.get());
                    out_ << ']';
                } else if constexpr (std::is_same_v<T, HirField>) {
                    write_expr(e.target.get());
                    out_ << '.' << e.field_name << '#' << e.field_index;
                } else if constexpr (std::is_same_v<T, HirDeref>) {
                    write_expr(e.target.get());
                    out_ << (e.check_gen_required ? ".*[gen-check]"
                                                  : ".*[elided]");
                } else if constexpr (std::is_same_v<T, HirAddrOf>) {
                    write_expr(e.target.get());
                    out_ << (e.is_mut ? ".&mut" : ".&");
                } else if constexpr (std::is_same_v<T, HirTry>) {
                    write_expr(e.target.get());
                    out_ << '?';
                } else if constexpr (std::is_same_v<T, HirStructLit>) {
                    out_ << "struct#" << e.struct_id << "{";
                    for (std::size_t i = 0; i < e.fields.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_expr(e.fields[i].get());
                    }
                    out_ << '}';
                } else if constexpr (std::is_same_v<T, HirEnumLit>) {
                    out_ << "enum#" << e.enum_id << "::tag#" << e.variant_index
                         << '(';
                    for (std::size_t i = 0; i < e.payload.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_expr(e.payload[i].get());
                    }
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, HirArrayLit>) {
                    out_ << '[';
                    for (std::size_t i = 0; i < e.elements.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_expr(e.elements[i].get());
                    }
                    out_ << ']';
                } else if constexpr (std::is_same_v<T, HirTupleLit>) {
                    out_ << '(';
                    for (std::size_t i = 0; i < e.elements.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_expr(e.elements[i].get());
                    }
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, HirFormatExpr>) {
                    out_ << "fstr(";
                    for (std::size_t i = 0; i < e.parts.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        if (!e.parts[i].is_expr) {
                            out_ << '"' << e.parts[i].text << '"';
                        } else {
                            write_expr(e.parts[i].expr.get());
                            if (!e.parts[i].spec_raw.empty())
                                out_ << ':' << e.parts[i].spec_raw;
                        }
                    }
                    out_ << ')';
                } else if constexpr (std::is_same_v<T, HirClosure>) {
                    out_ << "closure @" << e.lifted_fn_name << '[';
                    for (std::size_t i = 0; i < e.captures.size(); ++i) {
                        if (i > 0) out_ << ", ";
                        write_expr(e.captures[i].get());
                    }
                    out_ << ']';
                } else if constexpr (std::is_same_v<T, HirIf>) {
                    out_ << "if ";
                    for (std::size_t i = 0; i < e.branches.size(); ++i) {
                        if (i > 0) out_ << " else if ";
                        write_expr(e.branches[i].condition.get());
                        out_ << ' ';
                        if (e.branches[i].body) write_block(*e.branches[i].body, 2);
                    }
                    if (e.else_block) {
                        out_ << " else ";
                        write_block(*e.else_block, 2);
                    }
                } else if constexpr (std::is_same_v<T, HirMatch>) {
                    out_ << "match ";
                    write_expr(e.scrutinee.get());
                    out_ << " { ... }";
                } else if constexpr (std::is_same_v<T, HirSelect>) {
                    out_ << "select { " << e.arms.size() << " arms }";
                } else if constexpr (std::is_same_v<T, HirBoxAny>) {
                    out_ << "box-any ";
                    write_expr(e.value.get());
                } else if constexpr (std::is_same_v<T, HirInterfaceValue>) {
                    out_ << "interface-value ";
                    write_expr(e.value.get());
                } else if constexpr (std::is_same_v<T, HirUnionWrap>) {
                    out_ << "union-wrap[" << e.member_index << "] ";
                    write_expr(e.value.get());
                } else if constexpr (std::is_same_v<T, HirBlockExpr>) {
                    out_ << "block ";
                    if (e.body) write_block(*e.body, 2);
                } else if constexpr (std::is_same_v<T, HirRegionExpr>) {
                    out_ << "region ";
                    if (e.from) {
                        out_ << "from ";
                        write_expr(e.from.get());
                        out_ << ' ';
                    }
                    if (e.body) write_block(*e.body, 2);
                }
            },
            expr->kind);
        out_ << " : " << mod_.types.to_string(expr->type) << ')';
    }

    const HirFunction* cur_fn_ = nullptr;
    const HirModule& mod_;
    std::ostream& out_;
};

} // namespace

void print_hir(const HirModule& module, std::ostream& out)
{
    HirPrinter printer(module, out);
    printer.write_module();
}

std::string format_hir(const HirModule& module)
{
    std::ostringstream os;
    print_hir(module, os);
    return os.str();
}

} // namespace slang::hir
