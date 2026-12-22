/// @file
/// @brief Implementation of the resource-ownership queries over typed HIR.

#include "slang/hir/drop_info.hpp"

#include <algorithm>
#include <type_traits>
#include <variant>
#include <vector>
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

namespace slang {
namespace hir {

namespace {

/// @brief Tells whether a type, or a part that it holds by value, fits.
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @param path Types being visited; stops on by-value cycles, which sema
///        rejects (`S0021`) but may still hand to later passes.
/// @param fits Asked for each type before its parts.
/// @return `true` when one fits.
template <class Fits>
bool any_part(const HirModule& mod, TypeId id, std::vector<TypeId>& path, const Fits& fits)
{
    if (id == kInvalidTypeId || std::ranges::contains(path, id))
        return false;
    if (fits(id))
        return true;
    path.push_back(id);
    const auto part = [&](TypeId t) { return any_part(mod, t, path, fits); };
    const bool result = std::visit(
        [&](const auto& k) -> bool {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, StructType>) {
                return std::ranges::any_of(mod.structs[k.struct_id].fields, part,
                                           &HirStructField::type);
            } else if constexpr (std::is_same_v<T, EnumType>) {
                return std::ranges::any_of(
                    mod.enums[k.enum_id].variants, [&](const auto& v) {
                        return std::ranges::any_of(v.payload, part);
                    });
            } else if constexpr (std::is_same_v<T, TupleType>) {
                return std::ranges::any_of(k.elems, part);
            } else if constexpr (std::is_same_v<T, UnionType>) {
                return std::ranges::any_of(k.members, part);
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return part(k.elem);
            } else {
                return false;
            }
        },
        mod.types.get(id).kind);
    path.pop_back();
    return result;
}

/// @brief Recursive worker behind type_needs_relocate().
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @param path Types being visited; stops on by-value cycles.
/// @return `true` when @p id may own region memory.
bool needs_relocate_rec(const HirModule& mod, TypeId id,
                        std::vector<TypeId>& path)
{
    if (id == kInvalidTypeId || std::ranges::find(path, id) != path.end())
        return false;

    path.push_back(id);
    const auto any_of = [&](const std::vector<TypeId>& ids) {
        return std::ranges::any_of(ids, [&](TypeId t) {
            return needs_relocate_rec(mod, t, path);
        });
    };
    const bool result = std::visit(
        [&](const auto& k) -> bool {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, StructType>) {
                const auto& hs = mod.structs[k.struct_id];
                return !hs.relocate_fn_name.empty() ||
                       std::ranges::any_of(hs.fields, [&](const auto& f) {
                           return needs_relocate_rec(mod, f.type, path);
                       });
            } else if constexpr (std::is_same_v<T, EnumType>) {
                return std::ranges::any_of(
                    mod.enums[k.enum_id].variants,
                    [&](const auto& v) { return any_of(v.payload); });
            } else if constexpr (std::is_same_v<T, TupleType>) {
                return any_of(k.elems);
            } else if constexpr (std::is_same_v<T, UnionType>) {
                return any_of(k.members);
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return needs_relocate_rec(mod, k.elem, path);
            } else {
                return false;
            }
        },
        mod.types.get(id).kind);
    path.pop_back();
    return result;
}

/// @brief Recursive worker behind type_holds_mut().
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @param path Types being visited; stops on by-value cycles.
/// @return `true` when a value of @p id holds a `*mut` or `[]mut`.
bool holds_mut_rec(const HirModule& mod, TypeId id, std::vector<TypeId>& path)
{
    if (id == kInvalidTypeId || std::ranges::find(path, id) != path.end())
        return false;

    path.push_back(id);
    const auto any_of = [&](const std::vector<TypeId>& ids) {
        return std::ranges::any_of(
            ids, [&](TypeId t) { return holds_mut_rec(mod, t, path); });
    };
    const bool result = std::visit(
        [&](const auto& k) -> bool {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, PointerType> ||
                          std::is_same_v<T, SliceType>) {
                return k.is_mut;
            } else if constexpr (std::is_same_v<T, StructType>) {
                return std::ranges::any_of(
                    mod.structs[k.struct_id].fields, [&](const auto& f) {
                        return holds_mut_rec(mod, f.type, path);
                    });
            } else if constexpr (std::is_same_v<T, EnumType>) {
                return std::ranges::any_of(
                    mod.enums[k.enum_id].variants,
                    [&](const auto& v) { return any_of(v.payload); });
            } else if constexpr (std::is_same_v<T, TupleType>) {
                return any_of(k.elems);
            } else if constexpr (std::is_same_v<T, UnionType>) {
                return any_of(k.members);
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return holds_mut_rec(mod, k.elem, path);
            } else {
                return false;
            }
        },
        mod.types.get(id).kind);
    path.pop_back();
    return result;
}

/// @brief Recursive worker behind type_holds_reference().
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @param path Types being visited; stops on by-value cycles.
/// @return `true` when a value of @p id may hold a reference.
bool holds_reference_rec(const HirModule& mod, TypeId id,
                         std::vector<TypeId>& path)
{
    if (id == kInvalidTypeId || std::ranges::find(path, id) != path.end())
        return false;

    path.push_back(id);
    const auto any_of = [&](const std::vector<TypeId>& ids) {
        return std::ranges::any_of(ids, [&](TypeId t) {
            return holds_reference_rec(mod, t, path);
        });
    };
    const bool result = std::visit(
        [&](const auto& k) -> bool {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, PointerType> ||
                          std::is_same_v<T, SliceType> ||
                          std::is_same_v<T, StrType> ||
                          std::is_same_v<T, FunctionType> ||
                          std::is_same_v<T, TaskType> ||
                          std::is_same_v<T, AnyType> ||
                          std::is_same_v<T, InterfaceType> ||
                          std::is_same_v<T, TypeParamType>) {
                return true;
            } else if constexpr (std::is_same_v<T, StructType>) {
                const auto& hs = mod.structs[k.struct_id];
                // An `Owned![Shape]` is only made from what holds none.
                const bool owns_object =
                    !hs.type_args.empty() &&
                    std::holds_alternative<InterfaceType>(
                        mod.types.get(hs.type_args.front()).kind);
                return (!owns_object && any_of(hs.type_args)) ||
                       std::ranges::any_of(hs.fields, [&](const auto& f) {
                           return holds_reference_rec(mod, f.type, path);
                       });
            } else if constexpr (std::is_same_v<T, EnumType>) {
                const auto& he = mod.enums[k.enum_id];
                return any_of(he.type_args) ||
                       std::ranges::any_of(he.variants, [&](const auto& v) {
                           return any_of(v.payload);
                       });
            } else if constexpr (std::is_same_v<T, TupleType>) {
                return any_of(k.elems);
            } else if constexpr (std::is_same_v<T, UnionType>) {
                return any_of(k.members);
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return holds_reference_rec(mod, k.elem, path);
            } else {
                return false;
            }
        },
        mod.types.get(id).kind);
    path.pop_back();
    return result;
}

} // namespace

bool type_holds_mut(const HirModule& mod, TypeId id)
{
    std::vector<TypeId> path;
    return holds_mut_rec(mod, id, path);
}

bool type_holds_reference(const HirModule& mod, TypeId id)
{
    std::vector<TypeId> path;
    return holds_reference_rec(mod, id, path);
}

bool type_needs_relocate(const HirModule& mod, TypeId id)
{
    std::vector<TypeId> path;
    return needs_relocate_rec(mod, id, path);
}

std::string_view handle_drop_fn(const TypeTable& types, TypeId id)
{
    return std::visit(
        [](const auto& k) -> std::string_view {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, RegionType>)
                return "slang_rt_region_drop";
            else if constexpr (std::is_same_v<T, TaskType>)
                return "slang_rt_task_drop";
            else if constexpr (std::is_same_v<T, ChanType>)
                return "slang_rt_chan_drop";
            else if constexpr (std::is_same_v<T, BigIntType>)
                return "slang_rt_bigint_drop";
            else if constexpr (std::is_same_v<T, BigRatType>)
                return "slang_rt_bigrat_drop";
            else if constexpr (std::is_same_v<T, BigFloatType>)
                return "slang_rt_bigfloat_drop";
            else if constexpr (std::is_same_v<T, FunctionType>)
                return "slang_rt_shared_drop";
            else if constexpr (std::is_same_v<T, AnyType>)
                return "slang_rt_any_drop";
            else
                return {};
        },
        types.get(id).kind);
}

std::string_view handle_clone_fn(const TypeTable& types, TypeId id)
{
    return std::visit(
        [](const auto& k) -> std::string_view {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, ChanType>)
                return "slang_rt_chan_retain";
            else if constexpr (std::is_same_v<T, BigIntType>)
                return "slang_rt_bigint_clone";
            else if constexpr (std::is_same_v<T, BigRatType>)
                return "slang_rt_bigrat_clone";
            else if constexpr (std::is_same_v<T, BigFloatType>)
                return "slang_rt_bigfloat_clone";
            else if constexpr (std::is_same_v<T, FunctionType>)
                return "slang_rt_shared_retain";
            else if constexpr (std::is_same_v<T, AnyType>)
                return "slang_rt_any_retain";
            else
                return {};
        },
        types.get(id).kind);
}

bool type_needs_drop(const HirModule& mod, TypeId id)
{
    std::vector<TypeId> path;
    return any_part(mod, id, path, [&](TypeId part) {
        const auto* st = std::get_if<StructType>(&mod.types.get(part).kind);
        return !handle_drop_fn(mod.types, part).empty() ||
               (st != nullptr && mod.structs[st->struct_id].implements_drop);
    });
}

bool dropping_may_wait(const HirModule& mod, TypeId id, const FunctionMayWait& may_wait)
{
    std::vector<TypeId> path;
    return any_part(mod, id, path, [&](TypeId part) {
        const auto& kind = mod.types.get(part).kind;
        const auto* st = std::get_if<StructType>(&kind);
        return std::holds_alternative<TaskType>(kind) ||
               (st != nullptr && !mod.structs[st->struct_id].drop_fn_name.empty() &&
                may_wait(mod.structs[st->struct_id].drop_fn_name));
    });
}

std::string drop_fn_name(const HirModule& mod, TypeId id)
{
    if (const auto fn = handle_drop_fn(mod.types, id); !fn.empty())
        return std::string(fn);
    if (const auto* st = std::get_if<StructType>(&mod.types.get(id).kind)) {
        const auto& hs = mod.structs[st->struct_id];
        if (hs.implements_drop)
            return hs.drop_fn_name;
    }
    return "drop_glue";
}

bool is_borrowed_value(const HirExpr& expr)
{
    if (const auto* lref = std::get_if<HirLocalRef>(&expr.kind))
        return !lref->is_move;
    return std::holds_alternative<HirField>(expr.kind) ||
           std::holds_alternative<HirIndex>(expr.kind) ||
           std::holds_alternative<HirDeref>(expr.kind);
}

} // namespace hir
} // namespace slang
