/// @file
/// @brief Reference checks of places: variables, fields, elements, and what pointers lead to.

#include "borrow_pass.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <array>
#include <optional>
#include <utility>
#include <variant>
#include "slang/hir/expressions.hpp"

namespace slang::sema {

using namespace slang::hir;

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirLocalRef& ref)
{
    const LocalId id = ref.local_id;
    if (id >= flow_.loans.size())
        return {};
    if (holds_ref_local(id))
        check_use(flow_.loans[id], support::format("'{}'", ref.name), expr.span);
    check_named_place(id, expr.span);
    if (ref.is_move) {
        write_local(id, expr.span);
        // A task goes on using its references, but from its new place.
        if (id < has_task_.size() && has_task_[id] != 0)
            return std::exchange(flow_.loans[id], {});
    } else
        read_local(id, expr.span);
    return flow_.loans[id];
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirIndex& e)
{
    Loans target = eval(e.target.get());
    (void)eval_beside(target, e.target.get(), e.index.get());
    if (e.target != nullptr && !is_array(e.target->type))
        return through(target);
    return target;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirField& e)
{
    Loans target = eval(e.target.get());
    return e.auto_deref ? through(target) : target;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirDeref& e)
{
    return through(eval(e.target.get()));
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirSlice& e)
{
    Loans out;
    if (e.target != nullptr && is_array(e.target->type))
        out = place_loans(*e.target, target_of(expr.type).is_mut);
    else
        out = eval(e.target.get());
    (void)eval_beside(out, e.target.get(), e.start.get());
    (void)eval_beside(out, e.target.get(), e.end.get());
    return out;
}

Loans BorrowPass::eval_kind(const HirExpr&, const HirAddrOf& e)
{
    if (e.target == nullptr)
        return {};
    return place_loans(*e.target, e.is_mut);
}

void BorrowPass::bind_in_place(LocalId id, const std::optional<Loans>& place,
                               const Loans& value)
{
    if (id >= is_alias_.size())
        return;
    const bool stays =
        place.has_value() && type_needs_drop(mod_, fn_->locals[id].type);
    is_alias_[id] = stays ? 1 : 0;
    flow_.loans[place_slot(id)] = stays ? *place : Loans{};
    flow_.loans[id] = holds_ref_local(id) ? value : Loans{};
}

void BorrowPass::check_named_place(LocalId id, source::SourceSpan span)
{
    if (is_alias_[id] != 0)
        check_use(flow_.loans[place_slot(id)],
                  support::format("'{}'", fn_->locals[id].name), span);
}

Place BorrowPass::eval_place(const HirExpr& expr, bool write)
{
    // What is moved out is a temporary, and the variable has ended.
    if (const auto* lref = std::get_if<HirLocalRef>(&expr.kind);
        lref != nullptr && !lref->is_move) {
        const LocalId id = lref->local_id;
        if (id >= flow_.loans.size())
            return {};
        if (holds_ref_local(id))
            check_use(flow_.loans[id], support::format("'{}'", lref->name),
                      expr.span);
        check_named_place(id, expr.span);
        if (is_alias_[id] != 0) {
            const auto slot = static_cast<LocalId>(place_slot(id));
            Loans place = flow_.loans[slot];
            if (write) {
                for (const Loan& l : place)
                    end_loans(l.kind, l.id, true, Ended::Changed, expr.span,
                              std::array{slot}, l.deep);
            }
            return behind(std::move(place));
        }
        if (write)
            write_local(id, expr.span);
        else
            read_local(id, expr.span);
        return Place{.local = id, .behind = {}, .is_temp = false, .temp = {}};
    }
    if (const auto* field = std::get_if<HirField>(&expr.kind);
        field != nullptr && field->target != nullptr) {
        if (field->auto_deref)
            return behind(eval(field->target.get()));
        return eval_place(*field->target, write);
    }
    if (const auto* index = std::get_if<HirIndex>(&expr.kind);
        index != nullptr && index->target != nullptr) {
        Place place = is_array(index->target->type)
                          ? eval_place(*index->target, write)
                          : behind(eval(index->target.get()));
        (void)eval_beside(place.behind, index->target.get(),
                          index->index.get());
        return place;
    }
    if (const auto* deref = std::get_if<HirDeref>(&expr.kind))
        return behind(eval(deref->target.get()));
    // Constants live as long as the program.
    if (std::holds_alternative<HirGlobalRef>(expr.kind) ||
        std::holds_alternative<HirStringLit>(expr.kind))
        return behind({});
    Loans held = eval(&expr);
    return Place{.local = std::nullopt,
                 .behind = {},
                 .is_temp = true,
                 .temp = {new_temp(expr.type, std::move(held))}};
}

Loans BorrowPass::place_value(const Place& place) const
{
    if (place.local.has_value())
        return flow_.loans[*place.local];
    if (place.is_temp)
        return through(place.temp);
    return through(place.behind);
}

Loans BorrowPass::place_as_loans(const Place& place)
{
    if (place.local.has_value())
        return {new_loan(OriginKind::Local, *place.local, false)};
    if (place.is_temp)
        return place.temp;
    return place.behind;
}

Place BorrowPass::behind(Loans ptr)
{
    return Place{.local = std::nullopt,
                 .behind = std::move(ptr),
                 .is_temp = false,
                 .temp = {}};
}

Loans BorrowPass::place_loans(const HirExpr& expr, bool is_mut)
{
    Place place = eval_place(expr, is_mut);
    if (place.local.has_value())
        return {new_loan(OriginKind::Local, *place.local, is_mut)};
    if (place.is_temp)
        return place.temp;
    return place.behind;
}

} // namespace slang::sema
