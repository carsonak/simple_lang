/// @file
/// @brief Implementation of TypeQueries.

#include "type_queries.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/packed.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <type_traits>
#include <variant>
#include <vector>

namespace slang::sema {

bool TypeQueries::is_type_compatible(TypeId actual,
                                        TypeId expected) const noexcept
{
    if (actual == expected || actual == mod_.types.never_ty() ||
        actual == mod_.types.error_ty() || expected == mod_.types.error_ty()) {
        return true;
    }
    // `*mut T` coerces to `*T`.
    const auto* ap = std::get_if<PointerType>(&mod_.types.get(actual).kind);
    const auto* ep =
        std::get_if<PointerType>(&mod_.types.get(expected).kind);
    if (ap && ep && ap->pointee == ep->pointee && (!ep->is_mut || ap->is_mut))
        return true;
    // A `String` is lent as a `str`.
    if (actual == mod_.types.string_ty() && expected == mod_.types.str_ty())
        return true;
    // `[]mut T` coerces to `[]T`.
    const auto* as = std::get_if<SliceType>(&mod_.types.get(actual).kind);
    const auto* es = std::get_if<SliceType>(&mod_.types.get(expected).kind);
    if (as && es && as->elem == es->elem && (!es->is_mut || as->is_mut))
        return true;
    // `[N]T` coerces to `[]T` and `[]mut T`; the type pass checks that
    // an array lent as `[]mut T` may be changed.
    const auto* aa = std::get_if<ArrayType>(&mod_.types.get(actual).kind);
    if (aa && es && aa->elem == es->elem)
        return true;
    // Any concrete non-void/non-error type coerces to Any.
    if (expected == mod_.types.any_ty() &&
        actual != mod_.types.void_ty() &&
        actual != mod_.types.error_ty()) {
        return true;
    }
    // Any member type coerces to Union![..., T, ...].
    if (const auto* ut =
            std::get_if<UnionType>(&mod_.types.get(expected).kind)) {
        for (TypeId m : ut->members) {
            if (m == actual)
                return true;
        }
    }
    return false;
}

bool TypeQueries::is_castable(TypeId src, TypeId dst) const
{
    const TypeTable& t = mod_.types;
    if (src == dst || src == t.error_ty() || dst == t.error_ty())
        return true;
    const bool src_param = has_bound(src, Bound::Numeric);
    const bool dst_param = has_bound(dst, Bound::Numeric);
    if (src_param || dst_param)
        return (src_param || t.is_numeric(src)) &&
               (dst_param || t.is_numeric(dst));
    const auto is_pointer = [&t](TypeId ty) {
        return ty == t.raw_ptr_ty() ||
               std::holds_alternative<PointerType>(t.get(ty).kind);
    };
    const auto is_int_like = [&t](TypeId ty) {
        return t.is_fixed_int(ty) || ty == t.bool_ty() || ty == t.char_ty();
    };
    if (is_pointer(src))
        return is_pointer(dst) || t.is_fixed_int(dst);
    if (is_pointer(dst))
        return t.is_fixed_int(src);
    if (is_int_like(src) && is_int_like(dst))
        return true;
    const auto is_packed = [&](TypeId ty) {
        return std::holds_alternative<StructType>(t.get(ty).kind) &&
               plain_bits(mod_, ty).has_value();
    };
    if ((is_packed(src) && t.is_fixed_int(dst)) ||
        (t.is_fixed_int(src) && is_packed(dst)))
        return plain_bits(mod_, src) == plain_bits(mod_, dst);
    const auto is_native_float = [&t](TypeId ty) {
        return ty == t.f32_ty() || ty == t.f64_ty();
    };
    const auto is_native = [&](TypeId ty) {
        return t.is_fixed_int(ty) || is_native_float(ty);
    };
    if (is_native(src) && is_native(dst))
        return true;
    if (src == t.bigint_ty())
        return is_native(dst) || dst == t.bigrat_ty() ||
               dst == t.bigfloat_ty();
    if (src == t.bigrat_ty() || src == t.bigfloat_ty())
        return is_native_float(dst);
    if (dst == t.bigint_ty() || dst == t.bigfloat_ty())
        return is_native(src);
    return dst == t.bigrat_ty() && t.is_fixed_int(src);
}

std::optional<TypeId> TypeQueries::result_error_type(TypeId type) const
{
    const auto* et = std::get_if<EnumType>(&mod_.types.get(type).kind);
    if (et == nullptr)
        return std::nullopt;
    bool has_ok = false;
    std::optional<TypeId> error;
    for (const auto& v : mod_.enums[et->enum_id].variants) {
        if (v.name == "Ok")
            has_ok = true;
        else if (v.name == "Err")
            error = v.payload.empty() ? mod_.types.void_ty() : v.payload[0];
    }
    return has_ok ? error : std::nullopt;
}

bool TypeQueries::drop_sees_reference(TypeId id,
                                         std::set<TypeId>& seen) const
{
    if (id == kInvalidTypeId || !seen.insert(id).second)
        return false;
    const auto any_of = [&](const std::vector<TypeId>& ids) {
        return std::ranges::any_of(
            ids, [&](TypeId t) { return drop_sees_reference(t, seen); });
    };
    return std::visit(
        [&](const auto& k) -> bool {
            using T = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<T, StructType>) {
                const auto& hs = mod_.structs[k.struct_id];
                if (hs.implements_drop &&
                    std::ranges::any_of(hs.fields, [&](const auto& f) {
                        return type_holds_reference(mod_, f.type);
                    }))
                    return true;
                std::vector<TypeId> parts = hs.type_args;
                for (const auto& f : hs.fields)
                    parts.push_back(f.type);
                return any_of(parts);
            } else if constexpr (std::is_same_v<T, EnumType>) {
                const auto& he = mod_.enums[k.enum_id];
                std::vector<TypeId> parts = he.type_args;
                for (const auto& v : he.variants)
                    parts.insert(parts.end(), v.payload.begin(),
                                 v.payload.end());
                return any_of(parts);
            } else if constexpr (std::is_same_v<T, TupleType>) {
                return any_of(k.elems);
            } else if constexpr (std::is_same_v<T, UnionType>) {
                return any_of(k.members);
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return drop_sees_reference(k.elem, seen);
            } else {
                return false;
            }
        },
        mod_.types.get(id).kind);
}

bool TypeQueries::is_compound(TypeId ty) const
{
    const auto& k = mod_.types.get(ty).kind;
    return std::holds_alternative<StructType>(k) ||
           std::holds_alternative<EnumType>(k) ||
           std::holds_alternative<TupleType>(k) ||
           std::holds_alternative<ArrayType>(k) ||
           std::holds_alternative<SliceType>(k) ||
           std::holds_alternative<UnionType>(k) ||
           std::holds_alternative<FunctionType>(k) ||
           std::holds_alternative<InterfaceType>(k) ||
           std::holds_alternative<VoidType>(k) ||
           std::holds_alternative<AnyType>(k);
}

bool TypeQueries::has_word_tag(TypeId type) const
{
    const auto& kind = mod_.types.get(type).kind;
    if (const auto* s = std::get_if<SignedIntType>(&kind))
        return s->bits <= 64;
    const auto* u = std::get_if<UnsignedIntType>(&kind);
    return u != nullptr && u->bits <= 64;
}

bool TypeQueries::has_bound(TypeId type, Bound::Kind kind) const
{
    const auto it = param_bounds_.find(type);
    if (it == param_bounds_.end())
        return false;
    return std::ranges::any_of(it->second, [kind](const Bound& b) {
        // Numbers can be ordered, and what can be ordered can be compared.
        return b.kind == kind ||
               // Not every number is Copy: a `bigint` has a destructor.
               (kind == Bound::Ord && b.kind == Bound::Numeric) ||
               (kind == Bound::Copy && b.kind == Bound::Word) ||
               (kind == Bound::Eq &&
                (b.kind == Bound::Numeric || b.kind == Bound::Ord ||
                 b.kind == Bound::Word));
    });
}

bool TypeQueries::is_type_param(TypeId type) const
{
    return type != kInvalidTypeId &&
           std::holds_alternative<TypeParamType>(mod_.types.get(type).kind);
}

} // namespace slang::sema
