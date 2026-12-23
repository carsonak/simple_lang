/// @file
/// @brief Reference checks of calls, and what a call may store where.

#include "borrow_pass.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

bool BorrowPass::lends_args(const HirCall& call) const
{
    const std::string& name = call.callee_name;
    if (name.empty() || name == "__slang_drop" || name == "dbg" ||
        name == "__slang_region_alloc")
        return false;
    const auto it = functions_.find(name);
    return it == functions_.end() || it->second->is_extern ||
           !it->second->intrinsic_name.empty();
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirCall& call)
{
    const bool goes_on = call.callee_name == "__slang_check";
    if (goes_on || call.callee_name == "__slang_assert") {
        (void)eval(call.args[0].get());
        // The message is made only when the condition does not hold.
        const Flow holds = flow_;
        for (std::size_t i = 1; i < call.args.size(); ++i)
            (void)eval(call.args[i].get());
        if (goes_on)
            flow_.merge(holds);
        else
            flow_ = holds;
        return {};
    }
    const std::uint32_t start = stamp_;
    // The arguments, and last the function value that is called.
    std::vector<PassedValue> values(call.args.size() + 1);
    for (PassedValue& v : values)
        pending_.push_back(&v.loans);
    PassedValue& callee = values.back();
    const auto eval_callee = [&] {
        callee.expr = call.callee_expr.get();
        callee.type = call.callee_expr->type;
        callee.loans = eval(call.callee_expr.get());
    };
    // A function value in a variable is read after the arguments.
    const bool in_place =
        call.callee_expr != nullptr && is_borrowed_value(*call.callee_expr);
    if (call.callee_expr != nullptr && !in_place)
        eval_callee();
    (void)eval(call.region_override.get());
    const bool lends = lends_args(call);
    for (const std::uint32_t i : in_order(call.order, call.args.size())) {
        const HirExpr* arg = call.args[i].get();
        if (arg == nullptr)
            continue;
        values[i].expr = arg;
        values[i].type = param_type(call, i, arg->type);
        Loans& loans = values[i].loans;
        // A builtin may hand back a view of an owned value it was lent.
        if (lends && type_needs_drop(mod_, arg->type) &&
            !holds_reference(arg->type)) {
            const bool changes =
                i == 0 && call.callee_name == "__slang_drop";
            loans = place_loans(*arg, changes);
            if (changes) {
                for (Loan& l : loans)
                    l.is_mut = true;
            }
        } else {
            loans = eval(arg);
        }
    }
    if (in_place)
        eval_callee();
    pending_.resize(pending_.size() - values.size());
    allow_earlier_reads(values, start);
    // Allocating in a region leaves what it already holds in place.
    if (call.callee_name != "__slang_region_alloc")
        hand_on_mut(values);
    check_call_conflicts(values, expr.span);
    for (PassedValue& v : values) {
        if (v.expr == nullptr)
            continue;
        if (check_use(v.loans,
                      &v == &callee ? "this function" : "this argument",
                      v.expr->span))
            continue;
        // The callee can also read what the target holds.
        Loans held = held_behind(v.type, v.loans);
        check_use(held, "what this leads to", v.expr->span);
    }
    if (call.callee_name == "__slang_panic") {
        flow_.reachable = false;
        return {};
    }
    store_passed(values, call.callee_name == kInterfaceCall);

    if (call.callee_name == "slang_rt_task_detach" && !values.empty() &&
        values[0].expr != nullptr) {
        check_sendable(values[0].loans, values[0].expr->span,
                       "a detached coroutine");
        if (const auto* lref = std::get_if<HirLocalRef>(&values[0].expr->kind);
            lref != nullptr && lref->local_id < flow_.loans.size()) {
            flow_.loans[lref->local_id].clear();
        }
    }
    if (call.callee_name == "slang_rt_task_cancel" && !values.empty() &&
        values[0].expr != nullptr) {
        if (const auto* lref = std::get_if<HirLocalRef>(&values[0].expr->kind);
            lref != nullptr && lref->local_id < flow_.loans.size()) {
            flow_.loans[lref->local_id].clear();
        }
    }
    if (call.is_coro_spawn) {
        for (const PassedValue& v : values) {
            if (v.expr != nullptr)
                check_one_coroutine(v.expr->type, v.loans, v.expr->span);
        }
    }
    Loans out;
    if (!holds_reference(expr.type))
        return out;
    RefTypes returned;
    collect_ref_types(expr.type, returned);
    if (returned.any)
        add_loans(out, hidden_values(call));
    // A function value among the arguments may return a view into another one.
    const bool is_held =
        call.returns_held &&
        std::ranges::none_of(values, [this](const PassedValue& v) {
            return std::ranges::any_of(
                levels_of(v.type, v.loans), [](const Level& level) {
                    return level.refs.any || level.refs.is_open ||
                           !level.refs.functions.empty();
                });
        });
    for (const PassedValue& v : values) {
        if (is_held) {
            add_loans(out, fitting_loans(returned, v.type, v.loans,
                                         Handing::Returned));
            continue;
        }
        // What an argument refers to may itself refer to the place.
        const auto levels = levels_of(v.type, v.loans);
        if (levels.empty())
            add_loans(out, v.loans); // An owned value that a builtin was lent.
        for (std::size_t i = 0; i < levels.size(); ++i) {
            if (!call.is_coro_spawn && i + 1 < levels.size() &&
                levels[i].refs.tasks.empty() &&
                hands_out_tasks(returned, levels[i + 1].refs))
                continue;
            if (may_point_into(returned, levels[i].refs))
                add_loans(out, levels[i].loans);
        }
        // The type of a function value does not tell what it can reach.
        RefTypes refs;
        collect_ref_types(v.type, refs);
        if (!refs.any)
            continue;
        for (const Loan& l : held_behind(v.type, v.loans)) {
            // Of a parameter, the types tell as much as the caller knows.
            if (l.kind != OriginKind::Outside)
                add_loan(out, l);
        }
    }
    // Those that have ended were reported with the argument.
    std::erase_if(out, [](const Loan& l) { return l.ended != Ended::No; });
    return out;
}

void BorrowPass::allow_earlier_reads(std::vector<PassedValue>& values,
                                     std::uint32_t start)
{
    for (PassedValue& v : values) {
        for (Loan& l : v.loans) {
            if (l.stamp >= start && l.ended == Ended::Used)
                l.ended = Ended::No;
        }
    }
}

Loans BorrowPass::eval_together(std::span<const std::unique_ptr<HirExpr>> exprs,
                                const std::vector<std::uint32_t>& order)
{
    const std::uint32_t start = stamp_;
    std::vector<PassedValue> values(exprs.size());
    for (const std::uint32_t i : in_order(order, exprs.size())) {
        pending_.push_back(&values[i].loans);
        if (exprs[i] != nullptr)
            values[i] = {.expr = exprs[i].get(),
                         .type = exprs[i]->type,
                         .loans = eval(exprs[i].get())};
    }
    pending_.resize(pending_.size() - values.size());
    allow_earlier_reads(values, start);
    for (PassedValue& v : values) {
        if (v.expr != nullptr)
            check_use(v.loans, "this value", v.expr->span);
    }
    Loans out;
    for (const PassedValue& v : values) {
        if (out.empty() && v.expr != nullptr)
            check_call_conflicts(values, v.expr->span);
        add_loans(out, v.loans);
    }
    return out;
}

bool BorrowPass::may_change(TypeId type) const
{
    RefTypes refs;
    collect_ref_types(type, refs);
    // Through a task one only gets at its result, which may have tasks again.
    for (std::size_t known = 0; known != refs.tasks.size();) {
        known = refs.tasks.size();
        for (const TypeId task : std::vector(refs.tasks.begin(), refs.tasks.end()))
            collect_ref_types(std::get<TaskType>(mod_.types.get(task).kind).result, refs);
    }
    return refs.has_untyped || refs.has_param || !refs.functions.empty() ||
           std::ranges::any_of(refs.types,
                               [this](TypeId t) { return target_of(t).is_mut; });
}

void BorrowPass::hand_on_mut(std::vector<PassedValue>& values)
{
    for (std::size_t i = 0; i < values.size(); ++i) {
        const PassedValue& value = values[i];
        if (value.expr == nullptr ||
            std::holds_alternative<HirAddrOf>(value.expr->kind))
            continue;
        const bool is_pointer = target_of(value.type).is_mut;
        if (!is_pointer && !may_change(value.type))
            continue;
        // The other values see the change; this one keeps its loans, and so do
        // the variables that it was read from.
        for (std::size_t j = 0; j < values.size(); ++j) {
            if (j != i)
                pending_.push_back(&values[j].loans);
        }
        const std::vector<LocalId> owners =
            ways_to_change(*value.expr, value.loans);
        for (const Loan& l : value.loans) {
            if ((l.kind == OriginKind::Local ||
                 l.kind == OriginKind::Outside) &&
                (is_pointer || l.is_mut))
                end_loans(l.kind, l.id, true, Ended::Changed,
                          value.expr->span, owners, l.deep);
        }
        pending_.resize(pending_.size() - (values.size() - 1));
    }
}

std::vector<LocalId> BorrowPass::ways_to_change(const HirExpr& pointer,
                                                const Loans& loans) const
{
    std::vector<LocalId> owners = holders(pointer);
    // Also what they were made from, such as the guard in `guard.*.&mut`.
    for (const Loan& l : loans) {
        if (l.kind == OriginKind::Local && l.is_mut)
            owners.push_back(l.id);
        else if (l.kind == OriginKind::Temp || l.kind == OriginKind::Frame)
            owners.push_back(temp_holder(l.id));
    }
    // The next round reads another pointer from there.
    for (std::size_t i = 0; i < owners.size(); ++i) {
        const auto from = item_sources_.find(owners[i]);
        if (from == item_sources_.end())
            continue;
        for (const LocalId id : from->second) {
            if (!std::ranges::contains(owners, id))
                owners.push_back(id);
        }
    }
    return owners;
}

void BorrowPass::end_replaced(const HirExpr& target, const Loans& behind,
                              Loans& value)
{
    const HirExpr* pointer = pointer_to(target);
    if (pointer == nullptr)
        return;
    std::vector<LocalId> keep = ways_to_change(*pointer, behind);
    const Content replaced = content_of(target.type);
    for (LocalId id = 0; id < fn_->locals.size(); ++id) {
        const TypeId type = fn_->locals[id].type;
        if (!flow_.loans[id].empty() && !may_overlap(type, target.type))
            keep.push_back(id);
        // Here the name itself stands for a place.
        const std::size_t slot = place_slot(id);
        if (!flow_.loans[slot].empty() && !may_hold(replaced, type) &&
            !may_hold(content_of(type), target.type))
            keep.push_back(static_cast<LocalId>(slot));
    }
    // A loop goes on when one element is exchanged, but not without the rest.
    for (const auto& [id, temp] : flow_.temps) {
        if (temp.elements != kInvalidTypeId && !replaced.is_open &&
            (temp.elements == target.type ? !replaced.is_recursive
                                          : !may_hold(replaced, temp.elements)))
            keep.push_back(temp_holder(id));
    }
    const bool may_refer = may_overlap(target.type, target.type);
    if (may_refer)
        pending_.push_back(&value);
    for (const Loan& l : behind) {
        // What a guard changes through a `*RefCell` is checked while running.
        if (l.is_mut && (l.kind == OriginKind::Local ||
                         l.kind == OriginKind::Outside))
            end_loans(l.kind, l.id, true, Ended::Changed, target.span, keep,
                      l.deep, !l.deep);
    }
    if (may_refer)
        pending_.pop_back();
}

const HirExpr* BorrowPass::pointer_to(const HirExpr& place) const
{
    const HirExpr* at = &place;
    while (at != nullptr) {
        if (const auto* field = std::get_if<HirField>(&at->kind)) {
            if (field->auto_deref)
                return field->target.get();
            at = field->target.get();
        } else if (const auto* index = std::get_if<HirIndex>(&at->kind)) {
            if (!is_array(index->target->type))
                return index->target.get();
            at = index->target.get();
        } else if (const auto* deref = std::get_if<HirDeref>(&at->kind)) {
            return deref->target.get();
        } else {
            return nullptr;
        }
    }
    return nullptr;
}

std::vector<LocalId> BorrowPass::holders(const HirExpr& expr) const
{
    const auto behind_pointer = [this](const std::vector<LocalId>& pointers) {
        std::vector<LocalId> out;
        for (const LocalId p : pointers) {
            for (const Loan& l : flow_.loans[p]) {
                if (l.kind == OriginKind::Local && l.id < flow_.loans.size())
                    out.push_back(l.id);
            }
        }
        return out;
    };
    if (const auto* local = std::get_if<HirLocalRef>(&expr.kind))
        return local->local_id < flow_.loans.size()
                   ? std::vector{local->local_id}
                   : std::vector<LocalId>{};
    if (const auto* cast = std::get_if<HirCast>(&expr.kind);
        cast != nullptr && cast->operand != nullptr)
        return holders(*cast->operand);
    if (const auto* field = std::get_if<HirField>(&expr.kind);
        field != nullptr && field->target != nullptr) {
        auto out = holders(*field->target);
        return field->auto_deref ? behind_pointer(out) : out;
    }
    if (const auto* index = std::get_if<HirIndex>(&expr.kind);
        index != nullptr && index->target != nullptr) {
        auto out = holders(*index->target);
        return is_array(index->target->type) ? out : behind_pointer(out);
    }
    const auto of_all = [this](const auto& parts) {
        std::vector<LocalId> out;
        for (const auto& part : parts) {
            if (part != nullptr)
                out.append_range(holders(*part));
        }
        return out;
    };
    if (const auto* made = std::get_if<HirStructLit>(&expr.kind))
        return of_all(made->fields);
    if (const auto* made = std::get_if<HirEnumLit>(&expr.kind))
        return of_all(made->payload);
    if (const auto* made = std::get_if<HirArrayLit>(&expr.kind))
        return of_all(made->elements);
    if (const auto* made = std::get_if<HirTupleLit>(&expr.kind))
        return of_all(made->elements);
    if (const auto* deref = std::get_if<HirDeref>(&expr.kind);
        deref != nullptr && deref->target != nullptr)
        return behind_pointer(holders(*deref->target));
    return {};
}

void BorrowPass::check_kept_arguments(const HirExpr& expr,
                                      const HirInterfaceValue& made,
                                      const HirInterface& iface)
{
    const auto* pointer =
        std::get_if<PointerType>(&mod_.types.get(expr.type).kind);
    if (pointer == nullptr)
        return; // An `Owned` of an interface holds no references at all.
    const auto& kind = mod_.types.get(made.source_type).kind;
    const auto* st = std::get_if<StructType>(&kind);
    const std::string& owner =
        st != nullptr ? st->name : std::get<EnumType>(kind).name;
    for (const HirInterfaceMethod& method : iface.methods) {
        const auto found =
            functions_.find(support::format("{}.{}", owner, method.name));
        if (found == functions_.end() || (method.is_mut && !pointer->is_mut))
            continue;
        const HirFunction& fn = *found->second;
        for (const auto& level : levels_of(fn.locals[fn.params[0]].type, {})) {
            const RefTypes storable = storable_types(level.refs);
            for (std::size_t i = 1; i < fn.params.size(); ++i) {
                const HirLocal& param = fn.locals[fn.params[i]];
                if (fitting_loans(storable, param.type,
                                  {new_loan(OriginKind::Outside, fn.params[i],
                                            false)},
                                  Handing::Kept)
                        .empty())
                    continue;
                report(Code::S0041,
                       support::format("'{}' of '{}' could keep its '{}', which "
                                       "calls through '{}' would not show",
                                       method.name,
                                       mod_.types.to_string(made.source_type),
                                       param.name,
                                       mod_.types.to_string(expr.type)),
                       expr.span,
                       "let the type own its values, or pass it to a function "
                       "with a type parameter");
                return;
            }
        }
    }
}

void BorrowPass::store_passed(const std::vector<PassedValue>& values,
                              bool is_interface)
{
    for (std::size_t i = is_interface ? 1 : 0; i < values.size(); ++i) {
        const PassedValue& into = values[i];
        if (into.expr == nullptr)
            continue;
        for (const auto& level : levels_of(into.type, into.loans)) {
            const RefTypes storable = storable_types(level.refs);
            if (storable.types.empty() && !storable.any)
                continue;
            Loans others;
            for (std::size_t j = 0; j < values.size(); ++j) {
                if (j != i && values[j].expr != nullptr)
                    add_loans(others,
                              fitting_loans(storable, values[j].type,
                                            values[j].loans, Handing::Kept));
            }
            store_into(behind(level.loans), others, into.expr->span);
        }
    }
}

bool BorrowPass::signature_shows(const Loan& place, const Loan& value) const
{
    const auto is_captured = [this](const Loan& l) {
        return std::ranges::contains(fn_->capture_unpack_locals, l.id);
    };
    // Who calls a closure does not see what it captured.
    if (is_captured(place) && !is_captured(value))
        return false;
    // What a region holds may point at the rest of it: they end together.
    if (place.id == value.id)
        return value.deep ||
               target_of(fn_->locals[place.id].type).type ==
                   mod_.types.region_ty();
    const auto levels = [this](const Loan& l) {
        auto all = levels_of(fn_->locals[l.id].type, {});
        if (l.deep && !all.empty())
            all.erase(all.begin());
        else
            all.resize(std::min<std::size_t>(all.size(), 1));
        return all;
    };
    const auto from = levels(value);
    return std::ranges::any_of(levels(place), [&](const Level& to) {
        const RefTypes storable = storable_types(to.refs);
        return std::ranges::any_of(from, [&](const Level& level) {
            return fits(storable, level.refs, Handing::Kept);
        });
    });
}

Loans BorrowPass::hidden_values(const HirCall& call)
{
    const auto found = hidden_.find(call.callee_name);
    return found != hidden_.end() ? in_open_region(found->second) : Loans{};
}

} // namespace slang::sema
