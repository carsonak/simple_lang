/// @file
/// @brief Fields of packed structs, which lie anywhere within their bytes.
///
/// A packed struct is an array of bytes in memory. To reach a field, all of them
/// are read as one integer, with the first field in its lowest bits.

#include "packed.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/packed.hpp"

#include <llvm/ADT/APInt.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>

#include <cstdint>
#include <variant>
#include "slang/ast/operators.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

llvm::IntegerType* PackedEmitter::packed_word_type(llvm::Type* type)
{
    return llvm::IntegerType::get(
        e_.ctx_, static_cast<unsigned>(
                  e_.mod_.getDataLayout().getTypeStoreSizeInBits(type)));
}

llvm::Value* PackedEmitter::value_to_bits(llvm::Value* value, TypeId type)
{
    auto* bits = llvm::IntegerType::get(e_.ctx_, plain_bits(e_.hir_, type).value_or(1));
    if (value->getType()->isStructTy()) {
        llvm::Value* word = e_.builder_.CreateAlignedLoad(
            packed_word_type(value->getType()), e_.spill(value, "packed"),
            llvm::Align(1));
        return e_.builder_.CreateTrunc(word, bits);
    }
    return e_.builder_.CreateBitCast(value, bits);
}

llvm::Value* PackedEmitter::bits_to_value(llvm::Value* bits, TypeId type)
{
    llvm::Type* to = e_.lower_type(type);
    if (!to->isStructTy())
        return e_.builder_.CreateBitCast(bits, to);
    llvm::AllocaInst* place = e_.create_entry_alloca(to, "packed");
    e_.builder_.CreateAlignedStore(
        e_.builder_.CreateZExt(bits, packed_word_type(to)), place, llvm::Align(1));
    return e_.builder_.CreateLoad(to, place);
}

llvm::Value* PackedEmitter::field_of_word(llvm::Value* word, std::uint32_t offset,
                                      TypeId type)
{
    return bits_to_value(
        e_.builder_.CreateTrunc(
            e_.builder_.CreateLShr(word, offset),
            llvm::IntegerType::get(e_.ctx_, plain_bits(e_.hir_, type).value_or(1))),
        type);
}

llvm::Value* PackedEmitter::emit_packed_field(const HirField& field,
                                          const HirStruct& owner, TypeId type)
{
    llvm::Type* bytes = e_.struct_types_[owner.id];
    llvm::Value* place = e_.field_base(field);
    if (place == nullptr)
        place = e_.spill(e_.emit_borrow(field.target.get()), "packed");
    llvm::Value* word = e_.builder_.CreateAlignedLoad(packed_word_type(bytes),
                                                   place, llvm::Align(1));
    return field_of_word(word, packed_offset(e_.hir_, owner, field.field_index),
                         type);
}

llvm::Value* PackedEmitter::emit_packed_literal(const HirStructLit& e)
{
    const HirStruct& owner = e_.hir_.structs[e.struct_id];
    llvm::StructType* bytes = e_.struct_types_[e.struct_id];
    llvm::IntegerType* word_type = packed_word_type(bytes);
    const auto values = e_.emit_operands(e.fields, e.order);
    llvm::Value* word = llvm::ConstantInt::get(word_type, 0);
    for (std::uint32_t i = 0; i < values.size(); ++i) {
        if (values[i] == nullptr)
            continue;
        llvm::Value* bits = e_.builder_.CreateZExt(
            value_to_bits(values[i], owner.fields[i].type), word_type);
        word = e_.builder_.CreateOr(
            word, e_.builder_.CreateShl(bits, packed_offset(e_.hir_, owner, i)));
    }
    llvm::AllocaInst* place = e_.create_entry_alloca(bytes, "packed");
    e_.builder_.CreateAlignedStore(word, place, llvm::Align(1));
    return e_.builder_.CreateLoad(bytes, place);
}

void PackedEmitter::emit_packed_assign(const HirAssign& a)
{
    // `h.inner.a` is a field of a field: the outermost one has an address.
    const auto* field = &std::get<HirField>(a.target->kind);
    const HirStruct* owner = packed_owner(e_.hir_, *a.target);
    std::uint32_t offset = packed_offset(e_.hir_, *owner, field->field_index);
    while (!field->auto_deref) {
        const HirStruct* outer = packed_owner(e_.hir_, *field->target);
        if (outer == nullptr)
            break;
        field = &std::get<HirField>(field->target->kind);
        owner = outer;
        offset += packed_offset(e_.hir_, *owner, field->field_index);
    }
    const bool is_compound = a.op != ast::AssignOp::Assign;
    llvm::Value* value = is_compound ? e_.emit_borrow(a.value.get())
                                     : e_.emit_expr(a.value.get());
    llvm::Value* place = e_.field_base(*field);
    if (place == nullptr || value == nullptr)
        return;

    const TypeId type = a.target->type;
    llvm::IntegerType* word_type = packed_word_type(e_.struct_types_[owner->id]);
    llvm::Value* word =
        e_.builder_.CreateAlignedLoad(word_type, place, llvm::Align(1));
    if (is_compound)
        value = e_.emit_binary_values(ast::compound_operator(a.op), type,
                                   field_of_word(word, offset, type), value);
    const auto mask = llvm::APInt::getBitsSet(
        word_type->getBitWidth(), offset,
        offset + plain_bits(e_.hir_, type).value_or(0));
    llvm::Value* bits =
        e_.builder_.CreateShl(
            e_.builder_.CreateZExt(value_to_bits(value, type), word_type), offset);
    e_.builder_.CreateAlignedStore(
        e_.builder_.CreateOr(e_.builder_.CreateAnd(word, ~mask), bits), place,
        llvm::Align(1));
}

} // namespace slang::codegen
