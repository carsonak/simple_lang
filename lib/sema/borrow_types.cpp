/// @file
/// @brief What types say about references: which of them a value can hold, and
///        where those can point.

#include "borrow_pass.hpp"

#include <algorithm>
#include <cstddef>
#include <set>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/ast/types.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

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
    bool repeats = false;
    Level level{.refs = {}, .loans = loans};
    collect_ref_types(type, level.refs);
    while (!level.refs.types.empty() || level.refs.any) {
        Level next{.refs = {}, .loans = through(level.loans)};
        for (const TypeId ref : level.refs.types) {
            const Target target = target_of(ref);
            if (target.type == kInvalidTypeId)
                continue;
            if (seen.insert(target.type).second)
                collect_ref_types(target.type, next.refs);
            else
                repeats = true;
        }
        levels.push_back(std::move(level));
        level = std::move(next);
    }
    // A list of nodes goes on for longer than its types do.
    for (std::size_t i = 1; repeats && i < levels.size(); ++i) {
        Loans& all = levels[i].loans;
        for (bool more = true; more;)
            more = add_loans(all, through(all));
    }
    return levels;
}

bool BorrowPass::hands_out_tasks(const RefTypes& returned, const RefTypes& behind)
{
    return !returned.tasks.empty() && returned.types.empty() &&
           returned.functions.empty() && !returned.has_param && !returned.has_untyped &&
           std::ranges::includes(behind.tasks, returned.tasks);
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
    if (place.is_open || !place.functions.empty())
        return value.any || !value.types.empty();
    if (!place.any && place.types.empty())
        return false;
    if (value.is_open || value.has_param)
        return true;
    const auto results_fit = [&](TypeId function) {
        RefTypes results;
        collect_ref_types(
            std::get<FunctionType>(mod_.types.get(function).kind).ret, results);
        return fits(place, results, how);
    };
    if (std::ranges::any_of(value.functions, results_fit))
        return true;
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

BorrowPass::Content BorrowPass::content_of(TypeId type) const
{
    Content out;
    std::vector<TypeId> parts{type};
    while (!parts.empty()) {
        const TypeId part = parts.back();
        parts.pop_back();
        if (part == kInvalidTypeId || !out.types.insert(part).second) {
            out.is_recursive = out.is_recursive || part == type;
            continue;
        }
        const auto& kind = mod_.types.get(part).kind;
        if (part == mod_.types.string_ty()) {
            out.has_bytes = true;
        } else if (const auto* array = std::get_if<ArrayType>(&kind)) {
            parts.push_back(array->elem);
        } else if (const auto* st = std::get_if<StructType>(&kind)) {
            const auto& hs = mod_.structs[st->struct_id];
            if (hs.implements_drop &&
                std::ranges::any_of(hs.fields, [&](const HirStructField& f) {
                    return holds_reference(f.type);
                }))
                out.is_guard = true;
            for (const auto& field : hs.fields) {
                parts.push_back(field.type);
                // Only type arguments tell what is behind a raw pointer.
                if (field.type != mod_.types.raw_ptr_ty())
                    continue;
                if (hs.type_args.empty())
                    out.is_open = true;
                parts.insert(parts.end(), hs.type_args.begin(),
                             hs.type_args.end());
            }
        } else if (const auto* en = std::get_if<EnumType>(&kind)) {
            for (const auto& v : mod_.enums[en->enum_id].variants)
                parts.insert(parts.end(), v.payload.begin(), v.payload.end());
        } else if (const auto* tuple = std::get_if<TupleType>(&kind)) {
            parts.insert(parts.end(), tuple->elems.begin(), tuple->elems.end());
        } else if (const auto* sum = std::get_if<UnionType>(&kind)) {
            parts.insert(parts.end(), sum->members.begin(), sum->members.end());
        } else if (const auto* number = std::get_if<UnsignedIntType>(&kind)) {
            out.has_bytes = out.has_bytes || number->bits == 8;
        } else if (target_of(part).is_mut) {
            out.is_guard = true;
        } else if (!std::holds_alternative<PointerType>(kind) &&
                   !std::holds_alternative<SliceType>(kind) &&
                   !std::holds_alternative<StrType>(kind) &&
                   !mod_.types.is_numeric(part) &&
                   part != mod_.types.bool_ty() &&
                   part != mod_.types.char_ty() &&
                   part != mod_.types.void_ty() &&
                   part != mod_.types.raw_ptr_ty()) {
            out.is_open = true;
        }
    }
    return out;
}

bool BorrowPass::may_hold(const Content& content, TypeId target) const
{
    if (content.is_open)
        return true;
    const auto* number =
        target == kInvalidTypeId
            ? nullptr
            : std::get_if<UnsignedIntType>(&mod_.types.get(target).kind);
    // A `str` has no target type: it points to bytes.
    if (target == kInvalidTypeId || (number != nullptr && number->bits == 8))
        return content.has_bytes;
    return content.types.contains(target);
}

bool BorrowPass::may_point_into(const RefTypes& returned,
                                const RefTypes& given) const
{
    if (returned.any || given.any)
        return true;
    return std::ranges::any_of(given.types, [&](TypeId ref) {
        Content content;
        if (ref == mod_.types.str_ty())
            content.has_bytes = true;
        else
            content = content_of(target_of(ref).type);
        // A guard has to live while what it guards is used, what is behind a
        // `*mut` may only be used through it, and a copy of an `Rc` leads to the
        // same memory.
        return content.is_guard ||
               std::ranges::any_of(returned.owners,
                                   [&](TypeId owner) {
                                       return content.types.contains(owner);
                                   }) ||
               std::ranges::any_of(returned.types, [&](TypeId r) {
                   return may_hold(content, target_of(r).type);
               });
    });
}

bool BorrowPass::may_overlap(TypeId holder, TypeId place) const
{
    RefTypes refs;
    collect_ref_types(holder, refs);
    if (refs.any)
        return true;
    const Content changed = content_of(place);
    return std::ranges::any_of(refs.types, [&](TypeId ref) {
        const TypeId target = target_of(ref).type;
        return may_hold(changed, target) ||
               (target != kInvalidTypeId && may_hold(content_of(target), place)) ||
               // Bytes are also what texts are made of.
               (target == kInvalidTypeId && changed.has_bytes);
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
            } else if constexpr (std::is_same_v<T, FunctionType>) {
                out.any = true;
                out.functions.insert(id);
            } else if constexpr (std::is_same_v<T, TypeParamType>) {
                out.any = true;
                out.has_param = true;
            } else if constexpr (std::is_same_v<T, TaskType>) {
                out.any = true;
                out.is_open = true;
                out.tasks.insert(id);
            } else if constexpr (std::is_same_v<T, AnyType> ||
                                 std::is_same_v<T, InterfaceType>) {
                out.any = true;
                out.is_open = true;
                out.has_untyped = true;
            } else if constexpr (std::is_same_v<T, StructType>) {
                const auto& hs = mod_.structs[k.struct_id];
                for (const TypeId a : hs.type_args) {
                    // What an `Owned![Shape]` holds has no references, which
                    // was checked when it was made.
                    if (!std::holds_alternative<InterfaceType>(
                            mod_.types.get(a).kind))
                        collect_ref_types(a, out);
                }
                for (const auto& f : hs.fields) {
                    collect_ref_types(f.type, out);
                    if (f.type == mod_.types.raw_ptr_ty())
                        out.owners.insert(id);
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

void BorrowPass::add_results_of_tasks(RefTypes& refs) const
{
    for (std::size_t known = 0; known != refs.tasks.size();) {
        known = refs.tasks.size();
        for (const TypeId task : std::vector(refs.tasks.begin(), refs.tasks.end()))
            collect_ref_types(std::get<TaskType>(mod_.types.get(task).kind).result, refs);
    }
}

} // namespace slang::sema
