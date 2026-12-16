/// @file
/// @brief Reference checks of expressions.

#include "borrow_pass.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace slang::sema {

using namespace slang::hir;

bool BorrowPass::is_raw_bytes(TypeId type) const
{
    if (type == kInvalidTypeId)
        return false;
    const auto* pt = std::get_if<PointerType>(&mod_.types.get(type).kind);
    if (pt == nullptr)
        return false;
    const auto* u =
        std::get_if<UnsignedIntType>(&mod_.types.get(pt->pointee).kind);
    return u != nullptr && u->bits == 8;
}

Loans BorrowPass::eval(const HirExpr* expr)
{
    if (expr == nullptr || !flow_.reachable)
        return {};
    Loans out = std::visit(
        [&](const auto& e) { return eval_kind(*expr, e); }, expr->kind);
    // Raw memory (`*mut u8`) is managed by hand, not by these rules.
    if (!holds_reference(expr->type) ||
        (is_raw_bytes(expr->type) &&
         !std::holds_alternative<HirAddrOf>(expr->kind)))
        out.clear();
    return out;
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirUnary& u)
{
    Loans v = eval(u.operand.get());
    const auto* lref = u.operand != nullptr
                           ? std::get_if<HirLocalRef>(&u.operand->kind)
                           : nullptr;
    if (u.op == ast::UnaryOp::Move && lref != nullptr)
        write_local(lref->local_id, expr.span);
    // A finished task no longer uses what it was given.
    if (u.op == ast::UnaryOp::Wait && lref != nullptr &&
        lref->local_id < flow_.loans.size()) {
        flow_.loans[lref->local_id].clear();
    }
    if (u.op == ast::UnaryOp::ChanRecv)
        return {};
    return v;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirBinary& b)
{
    (void)eval(b.lhs.get());
    if (b.op != ast::BinaryOp::And && b.op != ast::BinaryOp::Or) {
        (void)eval(b.rhs.get());
        return {};
    }
    const Flow skipped = flow_;
    (void)eval(b.rhs.get());
    flow_.merge(skipped);
    return {};
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirCast& c)
{
    return eval(c.operand.get());
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirTry& e)
{
    Loans v = eval(e.target.get());
    if (fn_ != nullptr && holds_reference(fn_->ret_type))
        check_escape(v, expr.span, "the error returned by '?'");
    return v;
}

Loans BorrowPass::eval_all(const std::vector<std::unique_ptr<HirExpr>>& exprs)
{
    Loans out;
    for (const auto& e : exprs)
        add_loans(out, eval(e.get()));
    return out;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirStructLit& e)
{
    return eval_all(e.fields);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirEnumLit& e)
{
    return eval_all(e.payload);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirArrayLit& e)
{
    return eval_all(e.elements);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirTupleLit& e)
{
    return eval_all(e.elements);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirFormatExpr& e)
{
    for (const auto& part : e.parts)
        (void)eval(part.expr.get());
    return {};
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirClosure& e)
{
    Loans out;
    for (std::size_t i = 0; i < e.capture_locals.size(); ++i) {
        const LocalId id = e.capture_locals[i];
        if (id >= flow_.loans.size())
            continue;
        if (is_capture_by_ref(mod_, e.capture_types[i],
                              e.capture_is_move[i])) {
            read_local(id, expr.span);
            add_loan(out, new_loan(OriginKind::Local, id, false));
            continue;
        }
        if (holds_ref_local(id)) {
            check_use(flow_.loans[id],
                      support::format("'{}'", fn_->locals[id].name), expr.span);
            add_loans(out, flow_.loans[id]);
        }
        if (e.capture_is_move[i])
            write_local(id, expr.span);
    }
    return out;
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirIf& e)
{
    push_frame(e.label);
    Flow done;
    Loans out;
    for (const auto& br : e.branches) {
        (void)eval(br.condition.get());
        const Flow otherwise = flow_;
        visit_block(br.body.get());
        done.merge(flow_);
        flow_ = otherwise;
    }
    visit_block(e.else_block.get());
    flow_.merge(done);
    add_loans(out, pop_frame(expr.span));
    return out;
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirMatch& e)
{
    // A matched place is not copied: the bindings name its payload.
    Loans payload;
    std::optional<Loans> alias;
    if (e.scrutinee != nullptr && is_borrowed_value(*e.scrutinee)) {
        const Place place = eval_place(*e.scrutinee, false);
        payload = place_value(place);
        alias = place_as_loans(place);
    } else {
        payload = eval(e.scrutinee.get());
    }
    push_frame(e.label);
    const Flow entry = flow_;
    Flow done;
    for (const auto& arm : e.arms) {
        flow_ = entry;
        const std::size_t mark = declared_.size();
        for (const LocalId id : arm.bound_locals) {
            if (id >= flow_.loans.size())
                continue;
            declare(id);
            alias_[id] = alias;
            flow_.loans[id] = holds_ref_local(id) ? payload : Loans{};
        }
        visit_block(arm.body.get());
        if (flow_.reachable)
            end_scope(mark, expr.span);
        declared_.resize(mark);
        done.merge(flow_);
    }
    flow_ = std::move(done);
    return pop_frame(expr.span);
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirSelect& e)
{
    for (const auto& arm : e.arms) {
        (void)eval(arm.chan.get());
        const Loans sent = eval(arm.send_val.get());
        if (arm.send_val != nullptr)
            check_sendable(sent, arm.send_val->span,
                           "a value sent on a channel");
    }
    push_frame({});
    const Flow entry = flow_;
    Flow done;
    for (const auto& arm : e.arms) {
        flow_ = entry;
        visit_block(arm.body.get());
        done.merge(flow_);
    }
    flow_ = std::move(done);
    return pop_frame(expr.span);
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirBoxAny& e)
{
    return eval(e.value.get());
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirUnionWrap& e)
{
    return eval(e.value.get());
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirBlockExpr& e)
{
    push_frame(e.label);
    visit_block(e.body.get());
    return pop_frame(expr.span);
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirRegionExpr& e)
{
    (void)eval(e.capacity.get());
    Loans pool = eval(e.from.get());
    push_frame(e.label);
    if (e.region_local.has_value() &&
        *e.region_local < flow_.loans.size()) {
        // `r` points at this block's region, and at the pool it borrows.
        const LocalId r = *e.region_local;
        declare(r);
        Loans own = std::move(pool);
        is_region_[r] = 1;
        add_loan(own, new_loan(OriginKind::Region, r, false));
        flow_.loans[r] = std::move(own);
    }
    visit_block(e.body.get());
    return pop_frame(expr.span);
}

} // namespace slang::sema
