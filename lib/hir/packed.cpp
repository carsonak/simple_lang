/// @file
/// @brief Layout of packed structs.

#include "slang/hir/packed.hpp"

#include <cstdint>
#include <optional>
#include <variant>
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

namespace slang::hir {

namespace {

/// Deeper nesting is an error elsewhere: the struct contains itself.
constexpr int kMaxNesting = 64;

/// @brief Implements plain_bits().
/// @param mod Module that owns the types.
/// @param id Type to query.
/// @param nesting Structs around it.
/// @return Bits, or nothing for a type that has no fixed bits.
std::optional<std::uint32_t> bits_of(const HirModule& mod, TypeId id,
                                     int nesting)
{
    if (id == kInvalidTypeId)
        return std::nullopt;
    const auto& kind = mod.types.get(id).kind;
    if (std::holds_alternative<BoolType>(kind))
        return 1U;
    if (const auto* i = std::get_if<SignedIntType>(&kind))
        return i->bits;
    if (const auto* u = std::get_if<UnsignedIntType>(&kind))
        return u->bits;
    if (const auto* f = std::get_if<FloatType>(&kind))
        return f->bits;
    const auto* st = std::get_if<StructType>(&kind);
    if (st == nullptr || nesting == kMaxNesting)
        return std::nullopt;
    const HirStruct& owner = mod.structs[st->struct_id];
    if (!owner.is_packed || owner.implements_drop)
        return std::nullopt;
    std::uint32_t sum = 0;
    for (const HirStructField& field : owner.fields) {
        const auto bits = bits_of(mod, field.type, nesting + 1);
        if (!bits.has_value())
            return std::nullopt;
        sum += *bits;
    }
    return sum;
}

} // namespace

std::optional<std::uint32_t> plain_bits(const HirModule& mod, TypeId id)
{
    return bits_of(mod, id, 0);
}

std::uint32_t packed_offset(const HirModule& mod, const HirStruct& owner,
                            std::uint32_t field)
{
    std::uint32_t offset = 0;
    for (std::uint32_t i = 0; i < field; ++i)
        offset += plain_bits(mod, owner.fields[i].type).value_or(0);
    return offset;
}

const HirStruct* packed_owner(const HirModule& mod, const HirExpr& expr)
{
    const auto* field = std::get_if<HirField>(&expr.kind);
    if (field == nullptr || field->target == nullptr)
        return nullptr;
    TypeId owner = field->target->type;
    if (const auto* pointer =
            std::get_if<PointerType>(&mod.types.get(owner).kind);
        pointer != nullptr && field->auto_deref)
        owner = pointer->pointee;
    const auto* st = std::get_if<StructType>(&mod.types.get(owner).kind);
    if (st == nullptr || !mod.structs[st->struct_id].is_packed)
        return nullptr;
    return &mod.structs[st->struct_id];
}

} // namespace slang::hir
