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

bool BorrowPass::changes_first_arg(std::string_view name)
{
    return name == "__slang_string_push" ||
           name == "__slang_string_push_char" ||
           name == "__slang_string_clear" || name == "__slang_drop";
}

Loans BorrowPass::eval_kind(const HirExpr& expr, const HirCall& call)
{
    const std::uint32_t start = stamp_;
    Loans callee = eval(call.callee_expr.get());
    (void)eval(call.region_override.get());
    if (call.callee_name == "__slang_size_of")
        return {};

    const bool lends = lends_args(call);
    std::vector<Loans> args(call.args.size());
    for (Loans& a : args)
        pending_.push_back(&a);
    for (std::size_t i = 0; i < call.args.size(); ++i) {
        const HirExpr* arg = call.args[i].get();
        if (arg == nullptr)
            continue;
        // A builtin may hand back a view of an owned value it was lent.
        if (lends && type_needs_drop(mod_, arg->type) &&
            !holds_reference(arg->type)) {
            const bool changes =
                i == 0 && changes_first_arg(call.callee_name);
            args[i] = place_loans(*arg, changes);
            if (changes) {
                for (Loan& l : args[i])
                    l.is_mut = true;
            }
        } else {
            args[i] = eval(arg);
        }
    }
    pending_.resize(pending_.size() - args.size());

    // Two-phase: what one argument reads does not end what another,
    // made in this same call, borrowed.
    for (Loans& a : args) {
        for (Loan& l : a) {
            if (l.stamp >= start && l.ended == Ended::Used)
                l.ended = Ended::No;
        }
    }
    // Handing on a `*mut` it holds lends the target again: other
    // references to it end, as for `x.&mut`. Allocating in a region
    // leaves what it already holds in place.
    const bool keeps_targets = call.callee_name == "__slang_region_alloc";
    for (std::size_t i = 0; i < args.size() && !keeps_targets; ++i) {
        const HirExpr* arg = call.args[i].get();
        if (arg == nullptr || std::holds_alternative<HirAddrOf>(arg->kind))
            continue;
        const auto* pt = std::get_if<PointerType>(
            &mod_.types.get(param_type(call, i, arg->type)).kind);
        if (pt == nullptr || !pt->is_mut)
            continue;
        const HirExpr* base = arg;
        while (const auto* cast = std::get_if<HirCast>(&base->kind)) {
            if (cast->operand == nullptr)
                break;
            base = cast->operand.get();
        }
        const auto* lref = std::get_if<HirLocalRef>(&base->kind);
        const Loans* own = lref != nullptr && lref->local_id < flow_.loans.size()
                               ? &flow_.loans[lref->local_id]
                               : nullptr;
        // The other arguments see the change; this one keeps its loan.
        for (std::size_t j = 0; j < args.size(); ++j) {
            if (j != i)
                pending_.push_back(&args[j]);
        }
        for (const Loan& l : args[i]) {
            if (l.kind == OriginKind::Local || l.kind == OriginKind::Outside)
                end_loans(l.kind, l.id, true, Ended::Changed, arg->span,
                          own, l.deep);
        }
        pending_.resize(pending_.size() - (args.size() - 1));
    }
    check_call_conflicts(args, expr.span);
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (call.args[i] != nullptr)
            check_use(args[i], "this argument", call.args[i]->span);
    }
    if (call.callee_name == "__slang_panic") {
        flow_.reachable = false;
        return {};
    }

    // A `*mut` parameter may keep the references passed with it.
    for (std::size_t i = 0; i < args.size(); ++i) {
        const HirExpr* arg = call.args[i].get();
        if (arg == nullptr)
            continue;
        const auto* pt = std::get_if<PointerType>(
            &mod_.types.get(param_type(call, i, arg->type)).kind);
        if (pt == nullptr || !pt->is_mut || !holds_reference(pt->pointee))
            continue;
        Loans others;
        for (std::size_t j = 0; j < args.size(); ++j) {
            if (j != i && call.args[j] != nullptr &&
                may_store(pt->pointee, call.args[j]->type))
                add_loans(others, args[j]);
        }
        const Place place{.local = std::nullopt,
                          .behind = args[i],
                          .is_temp = false,
                          .temp = {}};
        store_into(place, others, arg->span);
    }

    // Raw memory (`*mut u8`) comes from an allocator, not from a variable.
    if (is_raw_bytes(expr.type))
        return {};
    if (call.is_coro_spawn) {
        for (const auto& arg : call.args) {
            if (arg != nullptr)
                check_one_coroutine(arg->type, arg->span);
        }
    }
    Loans out = std::move(callee);
    for (const Loans& a : args)
        add_loans(out, a);
    return out;
}

bool BorrowPass::may_store(TypeId place, TypeId value) const
{
    RefTypes in_place;
    RefTypes in_value;
    collect_ref_types(place, in_place);
    collect_ref_types(value, in_value);
    if (in_place.any || in_value.any)
        return !in_place.types.empty() || in_place.any;
    return std::ranges::any_of(in_value.types, [&](TypeId t) {
        return in_place.types.contains(t);
    });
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
                for (const auto& f : hs.fields) {
                    if (!f.is_raw)
                        collect_ref_types(f.type, out);
                }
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
