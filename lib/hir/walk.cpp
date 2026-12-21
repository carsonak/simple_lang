/// @file
/// @brief Implementation of the walk over the expressions of a function.

#include "slang/hir/walk.hpp"

#include <functional>
#include <memory>
#include <type_traits>
#include <variant>
#include <vector>
#include "slang/hir/expressions.hpp"
#include "slang/hir/statements.hpp"

namespace slang::hir {
namespace {

/// @brief Walks the parts of statements and expressions.
class Walker {
public:
    /// @brief Prepares a walk.
    /// @param visit Receives each expression.
    explicit Walker(const std::function<void(const HirExpr&)>& visit)
        : visit_(visit)
    {
    }

    /// @brief Walks each part given: expressions, statements, blocks, or lists
    ///        of these; null parts are skipped.
    template <typename... Parts>
    void walk(const Parts&... parts)
    {
        (part(parts), ...);
    }

private:
    template <typename T>
    void part(const std::unique_ptr<T>& node)
    {
        if (node != nullptr)
            part(*node);
    }

    template <typename T>
    void part(const std::vector<T>& nodes)
    {
        for (const T& node : nodes)
            part(node);
    }

    void part(const HirExpr& expr)
    {
        visit_(expr);
        std::visit([this](const auto& e) { inside(e); }, expr.kind);
    }

    void part(const HirBlock& block) { part(block.stmts); }
    void part(const HirFormatPart& piece) { walk(piece.expr); }
    void part(const HirIfBranch& branch)
    {
        walk(branch.condition, branch.body);
    }
    void part(const HirMatchArm& arm) { walk(arm.literal, arm.body); }
    void part(const HirSelectArm& arm)
    {
        walk(arm.chan, arm.send_val, arm.body);
    }

    void part(const HirStmt& stmt)
    {
        std::visit([this](const auto& s) { inside(s); }, stmt.kind);
    }

    void inside(const HirLocalInit& s) { walk(s.init); }
    void inside(const HirAssign& s) { walk(s.target, s.value); }
    void inside(const HirChanSend& s) { walk(s.channel, s.value); }
    void inside(const HirReturn& s) { walk(s.value); }
    void inside(const HirBreak& s) { walk(s.value); }
    void inside(const HirYield& s) { walk(s.value); }
    void inside(const HirExprStmt& s) { walk(s.expr); }
    void inside(const HirBlock& s) { part(s); }
    void inside(const HirFor& f)
    {
        walk(f.init, f.condition, f.post, f.iterable, f.range_end, f.range_step,
             f.body, f.then_block, f.finally_block);
    }

    void inside(const HirUnary& e) { walk(e.operand); }
    void inside(const HirBinary& e) { walk(e.lhs, e.rhs); }
    void inside(const HirCast& e) { walk(e.operand); }
    void inside(const HirCall& e)
    {
        walk(e.callee_expr, e.args, e.region_override);
    }
    void inside(const HirIndex& e) { walk(e.target, e.index); }
    void inside(const HirSlice& e) { walk(e.target, e.start, e.end); }
    void inside(const HirField& e) { walk(e.target); }
    void inside(const HirDeref& e) { walk(e.target); }
    void inside(const HirAddrOf& e) { walk(e.target); }
    void inside(const HirTry& e) { walk(e.target); }
    void inside(const HirStructLit& e) { walk(e.fields); }
    void inside(const HirEnumLit& e) { walk(e.payload); }
    void inside(const HirArrayLit& e) { walk(e.elements); }
    void inside(const HirTupleLit& e) { walk(e.elements); }
    void inside(const HirFormatExpr& e) { walk(e.parts); }
    void inside(const HirClosure& e) { walk(e.captures); }
    void inside(const HirIf& e) { walk(e.branches, e.else_block); }
    void inside(const HirMatch& e) { walk(e.scrutinee, e.arms); }
    void inside(const HirSelect& e) { walk(e.arms); }
    void inside(const HirBoxAny& e) { walk(e.value); }
    void inside(const HirInterfaceValue& e) { walk(e.value); }
    void inside(const HirUnionWrap& e) { walk(e.value); }
    void inside(const HirBlockExpr& e) { walk(e.body); }
    void inside(const HirRegionExpr& e) { walk(e.cap, e.from, e.body); }

    /// @brief Literals, names, and `continue` have no parts.
    template <typename T>
    void inside(const T&)
    {
        static_assert(
            std::is_same_v<T, HirIntLit> || std::is_same_v<T, HirFloatLit> ||
            std::is_same_v<T, HirCharLit> || std::is_same_v<T, HirStringLit> ||
            std::is_same_v<T, HirBoolLit> || std::is_same_v<T, HirLocalRef> ||
            std::is_same_v<T, HirGlobalRef> || std::is_same_v<T, HirContinue> ||
            std::is_same_v<T, HirArgumentRef>);
    }

    const std::function<void(const HirExpr&)>& visit_;
};

} // namespace

void for_each_expression(const HirBlock* block,
                         const std::function<void(const HirExpr&)>& visit)
{
    if (block != nullptr)
        Walker(visit).walk(block->stmts);
}

void for_each_expression(const HirExpr* expr,
                         const std::function<void(const HirExpr&)>& visit)
{
    if (expr != nullptr)
        Walker(visit).walk(*expr);
}

} // namespace slang::hir
