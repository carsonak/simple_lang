/// @file
/// @brief Reference checks of statements and loops.

#include "borrow_pass.hpp"

#include "slang/support/format.hpp"

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace slang::sema {

using namespace slang::hir;

void BorrowPass::visit_block(const HirBlock* blk)
{
    if (blk == nullptr)
        return;
    const std::size_t mark = declared_.size();
    for (const auto& stmt : blk->stmts) {
        if (stmt != nullptr)
            visit_stmt(*stmt);
    }
    if (blk->is_scope) {
        if (flow_.reachable)
            end_scope(mark, blk->span);
        declared_.resize(mark);
    }
}

void BorrowPass::visit_stmt(const HirStmt& stmt)
{
    const std::uint32_t temps = next_temp_;
    std::visit([this](const auto& s) { visit_stmt_kind(s); }, stmt.kind);
    if (flow_.reachable)
        end_temps(temps, stmt_span(stmt));
}

source::SourceSpan BorrowPass::stmt_span(const HirStmt& stmt)
{
    return std::visit(
        [](const auto& s) -> source::SourceSpan {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, HirLocalInit>)
                return s.init != nullptr ? s.init->span
                                         : source::SourceSpan{};
            else if constexpr (std::is_same_v<T, HirAssign>)
                return s.target != nullptr ? s.target->span
                                           : source::SourceSpan{};
            else if constexpr (std::is_same_v<T, HirExprStmt>)
                return s.expr != nullptr ? s.expr->span
                                         : source::SourceSpan{};
            else if constexpr (std::is_same_v<T, HirBlock>)
                return s.span;
            else
                return source::SourceSpan{};
        },
        stmt.kind);
}

void BorrowPass::visit_stmt_kind(const HirLocalInit& s)
{
    Loans value = eval(s.init.get());
    if (s.local_id >= flow_.loans.size())
        return;
    const source::SourceSpan span =
        s.init != nullptr ? s.init->span : source::SourceSpan{};
    // A new variable: references into a previous one (a loop) end.
    end_loans(OriginKind::Local, s.local_id, true, Ended::Gone, span);
    flow_.loans[s.local_id] =
        holds_ref_local(s.local_id) ? std::move(value) : Loans{};
    declare(s.local_id);
}

void BorrowPass::visit_stmt_kind(const HirAssign& s)
{
    if (s.target == nullptr)
        return;
    Loans value = eval(s.value.get());
    const HirExpr& target = *s.target;
    if (const auto* lref = std::get_if<HirLocalRef>(&target.kind)) {
        const LocalId id = lref->local_id;
        if (id >= flow_.loans.size())
            return;
        write_local(id, target.span);
        if (s.op == ast::AssignOp::Assign)
            flow_.loans[id] = holds_ref_local(id) ? std::move(value)
                                                  : Loans{};
        return;
    }
    // A field or element: the place keeps its other references too.
    const Place place = eval_place(target, true);
    if (!holds_reference(target.type))
        return;
    store_into(place, value, target.span);
}

void BorrowPass::visit_stmt_kind(const HirChanSend& s)
{
    (void)eval(s.channel.get());
    const Loans value = eval(s.value.get());
    if (s.value != nullptr) {
        check_sendable(value, s.value->span, "a value sent on a channel");
        check_one_coroutine(s.value->type, s.value->span);
    }
}

void BorrowPass::check_one_coroutine(TypeId type, source::SourceSpan span)
{
    std::set<TypeId> seen;
    if (const std::string name = single_coroutine_type(type, seen);
        !name.empty()) {
        report(Code::S0043,
               support::format("'{}' belongs to one coroutine and cannot reach "
                           "another",
                           name),
               span, "share a Mutex or atomics through Arc instead");
    }
}

void BorrowPass::visit_stmt_kind(const HirReturn& s)
{
    const Loans value = eval(s.value.get());
    // Returning the active region itself is reported by sema (S0039).
    const auto* lref = s.value != nullptr
                           ? std::get_if<HirLocalRef>(&s.value->kind)
                           : nullptr;
    if (s.value != nullptr &&
        (lref == nullptr || lref->local_id >= is_region_.size() ||
         is_region_[lref->local_id] == 0))
        check_escape(value, s.value->span, "the returned value");
    flow_.reachable = false;
}

void BorrowPass::visit_stmt_kind(const HirBreak& s)
{
    jump(s.label, true, false, {}, {});
}

void BorrowPass::visit_stmt_kind(const HirContinue& s)
{
    jump(s.label, true, true, {}, {});
}

void BorrowPass::visit_stmt_kind(const HirYield& s)
{
    Loans value = eval(s.value.get());
    jump(s.label, false, false, std::move(value),
         s.value != nullptr ? s.value->span : source::SourceSpan{});
}

void BorrowPass::visit_stmt_kind(const HirExprStmt& s)
{
    if (s.expr == nullptr)
        return;
    const Loans value = eval(s.expr.get());
    // A coroutine whose task is dropped right away is never waited for.
    if (const auto* call = std::get_if<HirCall>(&s.expr->kind);
        call != nullptr && call->is_coro_spawn)
        check_sendable(value, s.expr->span,
                       "a coroutine that is not waited for");
}

void BorrowPass::visit_stmt_kind(const HirBlock& s)
{
    visit_block(&s);
}

void BorrowPass::visit_stmt_kind(const HirFor& f)
{
    const std::size_t mark = declared_.size();
    const std::uint32_t temps = next_temp_;
    if (f.init != nullptr)
        visit_stmt(*f.init);
    Loans items;
    const bool in_place = f.item_local.has_value() &&
                          !f.iterable_is_channel && f.range_end == nullptr &&
                          f.iterable != nullptr;
    if (in_place) {
        // Items of an array or slice are named where they are.
        const Place place = is_array(f.iterable->type)
                                ? eval_place(*f.iterable, false)
                                : behind(eval(f.iterable.get()));
        items = place_value(place);
        alias_[*f.item_local] = place_as_loans(place);
    } else {
        (void)eval(f.iterable.get());
    }
    (void)eval(f.range_end.get());
    if (f.index_local.has_value())
        declare(*f.index_local);
    if (f.item_local.has_value())
        declare(*f.item_local);

    push_frame(f.label, true);
    const Flow entry = flow_;
    Flow back_edge;
    Flow normal_exit;
    for (int round = 0; round < 2; ++round) {
        flow_ = entry;
        flow_.merge(back_edge);
        (void)eval(f.condition.get());
        if (f.mode != HirFor::Mode::Infinite &&
            (f.condition != nullptr || f.mode == HirFor::Mode::Range))
            normal_exit.merge(flow_);
        if (f.item_local.has_value() && flow_.reachable &&
            holds_ref_local(*f.item_local))
            flow_.loans[*f.item_local] = items;
        visit_block(f.body.get());
        flow_.merge(frames_.back().continues);
        if (f.post != nullptr)
            visit_stmt(*f.post);
        back_edge = flow_;
    }
    Frame frame = std::move(frames_.back());
    frames_.pop_back();

    flow_ = normal_exit;
    visit_block(f.then_block.get());
    flow_.merge(frame.exits);
    visit_block(f.finally_block.get());
    const source::SourceSpan end =
        f.body != nullptr ? f.body->span : source::SourceSpan{};
    if (flow_.reachable) {
        end_scope(mark, end);
        end_temps(temps, end);
    }
    declared_.resize(mark);
}

bool BorrowPass::is_array(TypeId type) const
{
    return type != kInvalidTypeId &&
           std::holds_alternative<ArrayType>(mod_.types.get(type).kind);
}

} // namespace slang::sema
