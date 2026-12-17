/// @file
/// @brief Reference checks of calls, and what a call may store where.

#include "borrow_pass.hpp"

#include "slang/hir/drop_info.hpp"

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
    store_passed(values);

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
    for (const PassedValue& v : values) {
        if (may_point_into(returned, v.type))
            add_loans(out, v.loans);
        // What an argument refers to may itself hold what is returned.
        add_loans(out, fitting_loans(returned, v.type, v.loans,
                                     Handing::Returned));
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
    return refs.any || std::ranges::any_of(refs.types, [this](TypeId t) {
               return target_of(t).is_mut;
           });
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
        std::vector<LocalId> owners = holders(*value.expr);
        // So does what they were made from, such as the guard in
        // `guard.get_mut()`: it is the way to what is changed.
        for (const Loan& l : value.loans) {
            if (l.kind == OriginKind::Local && l.is_mut)
                owners.push_back(l.id);
            else if (l.kind == OriginKind::Temp || l.kind == OriginKind::Frame)
                owners.push_back(temp_holder(l.id));
        }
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

void BorrowPass::store_passed(const std::vector<PassedValue>& values)
{
    for (std::size_t i = 0; i < values.size(); ++i) {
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

BorrowPass::Target BorrowPass::target_of(TypeId type) const
{
    if (type == kInvalidTypeId)
        return {};
    const auto& kind = mod_.types.get(type).kind;
    if (const auto* pointer = std::get_if<PointerType>(&kind))
        return {.type = pointer->pointee, .is_mut = pointer->is_mut};
    if (const auto* slice = std::get_if<SliceType>(&kind))
        return {.type = slice->elem, .is_mut = slice->is_mut, .is_slice = true};
    return {};
}

std::vector<BorrowPass::Level>
BorrowPass::levels_of(TypeId type, const Loans& loans) const
{
    std::vector<Level> levels;
    std::set<TypeId> seen;
    Level level{.refs = {}, .loans = loans};
    collect_ref_types(type, level.refs);
    while (!level.refs.types.empty() || level.refs.any) {
        Level next{.refs = {}, .loans = through(level.loans)};
        for (const TypeId ref : level.refs.types) {
            const Target target = target_of(ref);
            if (target.type != kInvalidTypeId &&
                seen.insert(target.type).second)
                collect_ref_types(target.type, next.refs);
        }
        levels.push_back(std::move(level));
        level = std::move(next);
    }
    return levels;
}

Loans BorrowPass::held_behind(TypeId type, const Loans& loans) const
{
    Loans out;
    const auto levels = levels_of(type, loans);
    for (std::size_t i = 0; i < levels.size(); ++i) {
        if (i > 0)
            add_loans(out, levels[i].loans);
        if (!levels[i].refs.any)
            continue;
        // From here on, types tell nothing.
        add_loans(out, through(levels[i].loans));
        for (bool more = true; more;)
            more = add_loans(out, through(out));
    }
    return out;
}

RefTypes BorrowPass::storable_types(const RefTypes& refs) const
{
    RefTypes out;
    for (const TypeId ref : refs.types) {
        const Target target = target_of(ref);
        if (target.is_mut)
            collect_ref_types(target.type, out);
        else if (target.type != kInvalidTypeId)
            collect_cell_types(target.type, out);
    }
    return out;
}

bool BorrowPass::fits(const RefTypes& place, const RefTypes& value,
                      Handing how) const
{
    if (place.any || value.any)
        return (place.any || !place.types.empty()) &&
               (value.any || !value.types.empty());
    return std::ranges::any_of(value.types, [&](TypeId v) {
        const Target from = target_of(v);
        return std::ranges::any_of(place.types, [&](TypeId p) {
            const Target to = target_of(p);
            // `*mut T` also goes where a `*T` is wanted.
            return p == v || (how == Handing::Returned && from.is_mut &&
                              from.type == to.type &&
                              from.is_slice == to.is_slice);
        });
    });
}

Loans BorrowPass::fitting_loans(const RefTypes& place, TypeId type,
                                const Loans& loans, Handing how) const
{
    Loans out;
    for (const Level& level : levels_of(type, loans)) {
        if (fits(place, level.refs, how))
            add_loans(out, level.loans);
    }
    return out;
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

void BorrowPass::collect_cell_types(TypeId id, RefTypes& out) const
{
    std::vector<TypeId> parts{id};
    std::set<TypeId> seen;
    while (!parts.empty()) {
        const TypeId part = parts.back();
        parts.pop_back();
        if (part == kInvalidTypeId || !seen.insert(part).second)
            continue;
        const auto& kind = mod_.types.get(part).kind;
        if (const auto* st = std::get_if<StructType>(&kind)) {
            const auto& hs = mod_.structs[st->struct_id];
            if (hs.is_cell) {
                collect_ref_types(part, out);
                continue;
            }
            parts.insert(parts.end(), hs.type_args.begin(),
                         hs.type_args.end());
            for (const auto& f : hs.fields)
                parts.push_back(f.type);
        } else if (const auto* et = std::get_if<EnumType>(&kind)) {
            for (const auto& v : mod_.enums[et->enum_id].variants)
                parts.insert(parts.end(), v.payload.begin(), v.payload.end());
        } else if (const auto* tuple = std::get_if<TupleType>(&kind)) {
            parts.insert(parts.end(), tuple->elems.begin(),
                         tuple->elems.end());
        } else if (const auto* sum = std::get_if<UnionType>(&kind)) {
            parts.insert(parts.end(), sum->members.begin(),
                         sum->members.end());
        } else if (const auto* array = std::get_if<ArrayType>(&kind)) {
            parts.push_back(array->elem);
        }
    }
}

bool BorrowPass::may_point_into(const RefTypes& returned, TypeId type) const
{
    RefTypes given;
    collect_ref_types(type, given);
    // A value without references is one that a builtin was lent.
    if (returned.any || given.any || given.types.empty())
        return true;
    const auto is_byte = [this](TypeId id) {
        const auto* number = std::get_if<UnsignedIntType>(&mod_.types.get(id).kind);
        return number != nullptr && number->bits == 8;
    };
    std::vector<TypeId> parts;
    for (const TypeId ref : given.types)
        parts.push_back(ref);
    std::set<TypeId> held;
    bool holds_bytes = false;
    while (!parts.empty()) {
        const TypeId part = parts.back();
        parts.pop_back();
        if (part == kInvalidTypeId || !held.insert(part).second)
            continue;
        const auto& kind = mod_.types.get(part).kind;
        if (part == mod_.types.str_ty() || part == mod_.types.string_ty()) {
            holds_bytes = true;
        } else if (const auto* pointer = std::get_if<PointerType>(&kind)) {
            parts.push_back(pointer->pointee);
        } else if (const auto* slice = std::get_if<SliceType>(&kind)) {
            parts.push_back(slice->elem);
        } else if (const auto* array = std::get_if<ArrayType>(&kind)) {
            parts.push_back(array->elem);
        } else if (const auto* st = std::get_if<StructType>(&kind)) {
            const auto& hs = mod_.structs[st->struct_id];
            parts.insert(parts.end(), hs.type_args.begin(), hs.type_args.end());
            for (const auto& field : hs.fields) {
                // Only type arguments tell what is behind a raw pointer.
                if (field.type == mod_.types.raw_ptr_ty() && hs.type_args.empty())
                    return true;
                parts.push_back(field.type);
            }
        } else if (const auto* en = std::get_if<EnumType>(&kind)) {
            for (const auto& v : mod_.enums[en->enum_id].variants)
                parts.insert(parts.end(), v.payload.begin(), v.payload.end());
        } else if (const auto* tuple = std::get_if<TupleType>(&kind)) {
            parts.insert(parts.end(), tuple->elems.begin(), tuple->elems.end());
        } else if (const auto* sum = std::get_if<UnionType>(&kind)) {
            parts.insert(parts.end(), sum->members.begin(), sum->members.end());
        } else if (!mod_.types.is_numeric(part) && part != mod_.types.bool_ty() &&
                   part != mod_.types.char_ty() &&
                   part != mod_.types.void_ty() &&
                   part != mod_.types.raw_ptr_ty()) {
            return true;
        }
    }
    return std::ranges::any_of(returned.types, [&](TypeId ref) {
        const TypeId target = target_of(ref).type;
        if (target == kInvalidTypeId || is_byte(target))
            return holds_bytes || std::ranges::any_of(held, is_byte);
        return held.contains(target);
    });
}

Loans BorrowPass::hidden_values(const HirCall& call)
{
    const auto found = hidden_.find(call.callee_name);
    return found != hidden_.end() ? in_open_region(found->second) : Loans{};
}

void BorrowPass::collect_ref_types(TypeId id, RefTypes& out) const
{
    if (id == kInvalidTypeId || !out.seen.insert(id).second)
        return;
    std::visit(
        [&](const auto& k) {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, PointerType> ||
                          std::is_same_v<T, SliceType> ||
                          std::is_same_v<T, StrType>) {
                out.types.insert(id);
            } else if constexpr (std::is_same_v<T, FunctionType> ||
                                 std::is_same_v<T, TaskType> ||
                                 std::is_same_v<T, AnyType> ||
                                 std::is_same_v<T, InterfaceType> ||
                                 std::is_same_v<T, TypeParamType>) {
                out.any = true;
            } else if constexpr (std::is_same_v<T, StructType>) {
                const auto& hs = mod_.structs[k.struct_id];
                for (const TypeId a : hs.type_args)
                    collect_ref_types(a, out);
                for (const auto& f : hs.fields)
                    collect_ref_types(f.type, out);
            } else if constexpr (std::is_same_v<T, EnumType>) {
                const auto& he = mod_.enums[k.enum_id];
                for (const TypeId a : he.type_args)
                    collect_ref_types(a, out);
                for (const auto& v : he.variants) {
                    for (const TypeId p : v.payload)
                        collect_ref_types(p, out);
                }
            } else if constexpr (std::is_same_v<T, TupleType>) {
                for (const TypeId e : k.elems)
                    collect_ref_types(e, out);
            } else if constexpr (std::is_same_v<T, UnionType>) {
                for (const TypeId m : k.members)
                    collect_ref_types(m, out);
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                collect_ref_types(k.elem, out);
            }
        },
        mod_.types.get(id).kind);
}

} // namespace slang::sema
