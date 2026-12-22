/// @file
/// @brief LLVM types and the layout of enum payloads.

#include "ir_emitter_impl.hpp"

#include "slang/hir/packed.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Metadata.h>
#include <llvm/IR/Module.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <type_traits>
#include <variant>
#include <vector>
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

void IrEmitter::ensure_sized(TypeId id)
{
    const auto& kind = hir_.types.get(id).kind;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        define_struct(st->struct_id);
    } else if (const auto* et = std::get_if<EnumType>(&kind)) {
        define_enum(et->enum_id);
    } else if (const auto* ar = std::get_if<ArrayType>(&kind)) {
        ensure_sized(ar->elem);
    } else if (const auto* tt = std::get_if<TupleType>(&kind)) {
        for (const TypeId el : tt->elems)
            ensure_sized(el);
    } else if (const auto* ut = std::get_if<UnionType>(&kind)) {
        for (const TypeId m : ut->members)
            ensure_sized(m);
    }
}

void IrEmitter::define_struct(std::size_t idx)
{
    if (struct_defined_[idx])
        return;
    struct_defined_[idx] = true;
    std::vector<llvm::Type*> fields;
    fields.reserve(hir_.structs[idx].fields.size());
    for (const auto& f : hir_.structs[idx].fields) {
        ensure_sized(f.type);
        fields.push_back(storage_type(f.type));
    }
    if (fields.empty())
        fields.push_back(i8_ty_);
    // Unless the order is kept, the fields with the largest alignment come
    // first, which leaves no padding between fields of sizes that are
    // multiples of their alignment. A stable sort keeps the declared order
    // among equals, so a struct whose fields align alike is unchanged.
    const HirStruct& hs = hir_.structs[idx];
    if (field_slots_.size() < hir_.structs.size())
        field_slots_.resize(hir_.structs.size());
    if (!hs.is_packed && !hs.keeps_order && fields.size() > 2) {
        const auto& dl = mod_.getDataLayout();
        std::vector<std::uint32_t> by_slot(fields.size());
        for (std::uint32_t i = 0; i < by_slot.size(); ++i)
            by_slot[i] = i;
        std::ranges::stable_sort(by_slot, std::greater{}, [&](std::uint32_t i) {
            return dl.getABITypeAlign(fields[i]).value();
        });
        if (!std::ranges::is_sorted(by_slot)) {
            std::vector<llvm::Type*> sorted;
            std::vector<std::uint32_t> slots(fields.size());
            llvm::SmallVector<llvm::Metadata*> order;
            for (std::uint32_t at = 0; at < by_slot.size(); ++at) {
                sorted.push_back(fields[by_slot[at]]);
                slots[by_slot[at]] = at;
                order.push_back(llvm::ConstantAsMetadata::get(
                    llvm::ConstantInt::get(i32_ty_, by_slot[at])));
            }
            fields = std::move(sorted);
            field_slots_[idx] = std::move(slots);
            // The layout report names the stored fields from this.
            mod_.getOrInsertNamedMetadata("slang.fields." + hs.name)
                ->addOperand(llvm::MDNode::get(ctx_, order));
        }
    }
    if (hir_.structs[idx].is_packed) {
        std::uint32_t bits = 0;
        for (const auto& f : hir_.structs[idx].fields)
            bits += plain_bits(hir_, f.type).value_or(0);
        fields = {llvm::ArrayType::get(i8_ty_, std::max(1U, (bits + 7) / 8))};
    }
    struct_types_[idx]->setBody(fields, hir_.structs[idx].is_packed);
}

void IrEmitter::define_enum(std::size_t idx)
{
    if (enum_defined_[idx])
        return;
    enum_defined_[idx] = true;
    std::uint64_t max_words = 1;
    for (const auto& v : hir_.enums[idx].variants) {
        for (const TypeId p : v.payload)
            ensure_sized(p);
        const std::uint64_t bytes =
            mod_.getDataLayout().getTypeAllocSize(variant_type(v));
        max_words = std::max(max_words, (bytes + 7) / 8);
    }
    enum_types_[idx]->setBody(
        {i32_ty_, llvm::ArrayType::get(i64_ty_, max_words)});
}

llvm::Type* IrEmitter::storage_type(TypeId id)
{
    llvm::Type* ty = lower_type(id);
    return ty->isVoidTy() ? i8_ty_ : ty;
}

llvm::StructType* IrEmitter::variant_type(const HirEnumVariant& v)
{
    std::vector<llvm::Type*> elems;
    elems.reserve(v.payload.size());
    for (const TypeId p : v.payload)
        elems.push_back(storage_type(p));
    return llvm::StructType::get(ctx_, elems);
}

llvm::Value* IrEmitter::enum_payload_ptr(llvm::Value* slot,
                                         std::uint32_t enum_id,
                                         std::uint32_t variant,
                                         std::uint32_t field)
{
    llvm::Value* area =
        builder_.CreateStructGEP(enum_types_[enum_id], slot, 1);
    return builder_.CreateStructGEP(
        variant_type(hir_.enums[enum_id].variants[variant]), area, field);
}

llvm::Value* IrEmitter::load_enum_payload(llvm::Value* slot,
                                          std::uint32_t enum_id,
                                          std::uint32_t variant,
                                          std::uint32_t field)
{
    llvm::Type* ty =
        lower_type(hir_.enums[enum_id].variants[variant].payload[field]);
    if (ty->isVoidTy())
        return nullptr;
    return builder_.CreateAlignedLoad(
        ty, enum_payload_ptr(slot, enum_id, variant, field),
        payload_align(ty));
}

void IrEmitter::store_enum_payload(llvm::Value* slot, std::uint32_t enum_id,
                                   std::uint32_t variant, std::uint32_t field,
                                   llvm::Value* val)
{
    if (val == nullptr || val->getType()->isVoidTy())
        return;
    builder_.CreateAlignedStore(
        val, enum_payload_ptr(slot, enum_id, variant, field),
        payload_align(val->getType()));
}

llvm::Align IrEmitter::payload_align(llvm::Type* ty) const
{
    return std::min(mod_.getDataLayout().getABITypeAlign(ty),
                    llvm::Align(8));
}

unsigned IrEmitter::member_slot(TypeId type, std::uint32_t index)
{
    const auto* st = std::get_if<StructType>(&hir_.types.get(type).kind);
    if (st == nullptr)
        return index;
    define_struct(st->struct_id);
    const auto& slots = field_slots_[st->struct_id];
    return slots.empty() ? index : slots[index];
}

llvm::Type* IrEmitter::lower_type(TypeId id)
{
    return std::visit(
        [this, id](const auto& t) -> llvm::Type* {
            using T = std::decay_t<decltype(t)>;
            if constexpr (std::is_same_v<T, VoidType> ||
                          std::is_same_v<T, NeverType>) {
                return void_ty_;
            } else if constexpr (std::is_same_v<T, BoolType>) {
                return i1_ty_;
            } else if constexpr (std::is_same_v<T, CharType>) {
                return i32_ty_;
            } else if constexpr (std::is_same_v<T, SignedIntType>) {
                return llvm::IntegerType::get(ctx_, t.bits);
            } else if constexpr (std::is_same_v<T, UnsignedIntType>) {
                return llvm::IntegerType::get(ctx_, t.bits);
            } else if constexpr (std::is_same_v<T, FloatType>) {
                return t.bits == 32 ? f32_ty_ : f64_ty_;
            } else if constexpr (std::is_same_v<T, StrType> ||
                                 std::is_same_v<T, SliceType>) {
                return str_ty_;
            } else if constexpr (std::is_same_v<T, ArrayType>) {
                return llvm::ArrayType::get(storage_type(t.elem), t.length);
            } else if constexpr (std::is_same_v<T, SimdType>) {
                return llvm::FixedVectorType::get(lower_type(t.elem), t.lanes);
            } else if constexpr (std::is_same_v<T, TupleType>) {
                if (t.elems.empty())
                    return void_ty_;
                std::vector<llvm::Type*> elems;
                elems.reserve(t.elems.size());
                for (TypeId el : t.elems)
                    elems.push_back(storage_type(el));
                return llvm::StructType::get(ctx_, elems);
            } else if constexpr (std::is_same_v<T, PointerType>) {
                if (std::holds_alternative<InterfaceType>(
                        hir_.types.get(t.pointee).kind))
                    return llvm::StructType::get(ctx_, {ptr_ty_, ptr_ty_});
                return t.is_region_fat ? static_cast<llvm::Type*>(fat_ptr_ty_)
                                       : static_cast<llvm::Type*>(ptr_ty_);
            } else if constexpr (std::is_same_v<T, StructType>) {
                return struct_types_[t.struct_id];
            } else if constexpr (std::is_same_v<T, EnumType>) {
                return enum_types_[t.enum_id];
            } else if constexpr (std::is_same_v<T, FunctionType>) {
                return closure_ty_;
            } else if constexpr (std::is_same_v<T, AnyType>) {
                return any_ty_;
            } else if constexpr (std::is_same_v<T, UnionType>) {
                if (auto it = union_types_.find(id); it != union_types_.end())
                    return it->second;
                const auto& dl = mod_.getDataLayout();
                std::uint64_t max_bytes = 8;
                for (TypeId m : t.members) {
                    llvm::Type* mty = lower_type(m);
                    if (!mty->isVoidTy()) {
                        const std::uint64_t sz = dl.getTypeAllocSize(mty);
                        if (sz > max_bytes)
                            max_bytes = sz;
                    }
                }
                const std::uint64_t max_words =
                    std::max<std::uint64_t>(1, (max_bytes + 7) / 8);
                auto* sty = llvm::StructType::get(
                    ctx_, {i32_ty_, llvm::ArrayType::get(i64_ty_, max_words)});
                union_types_[id] = sty;
                return sty;
            } else {
                // BigInt, BigRat, BigFloat, Region, Task, Chan
                return ptr_ty_;
            }
        },
        hir_.types.get(id).kind);
}

bool IrEmitter::is_unsigned_type(TypeId id) const noexcept
{
    return std::holds_alternative<UnsignedIntType>(hir_.types.get(id).kind);
}

bool IrEmitter::is_float_type(TypeId id) const noexcept
{
    return std::holds_alternative<FloatType>(hir_.types.get(id).kind);
}

bool IrEmitter::is_bigint_type(TypeId id) const noexcept
{
    return std::holds_alternative<BigIntType>(hir_.types.get(id).kind);
}

bool IrEmitter::is_bigrat_type(TypeId id) const noexcept
{
    return std::holds_alternative<BigRatType>(hir_.types.get(id).kind);
}

bool IrEmitter::is_bigfloat_type(TypeId id) const noexcept
{
    return std::holds_alternative<BigFloatType>(hir_.types.get(id).kind);
}

bool IrEmitter::is_big_type(TypeId id) const noexcept
{
    return is_bigint_type(id) || is_bigrat_type(id) || is_bigfloat_type(id);
}

} // namespace slang::codegen
