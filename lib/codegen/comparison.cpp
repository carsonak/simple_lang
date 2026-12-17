/// @file
/// @brief `==` and `<=>` of values that consist of parts.
///
/// Each type gets one function that compares two values through their addresses,
/// and calls that of each part in turn. Where a type writes `op ==` or `op <=>`,
/// that method is called instead.

#include "ir_emitter_impl.hpp"

#include "slang/hir/packed.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Intrinsics.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

bool IrEmitter::is_compared_by_parts(TypeId type) const
{
    const auto& kind = hir_.types.get(type).kind;
    return std::holds_alternative<StructType>(kind) ||
           std::holds_alternative<EnumType>(kind) ||
           std::holds_alternative<TupleType>(kind) ||
           std::holds_alternative<ArrayType>(kind) ||
           std::holds_alternative<SliceType>(kind);
}

llvm::Value* IrEmitter::emit_comparison(const HirBinary& b, TypeId res_ty)
{
    const TypeId type = b.lhs->type;
    const bool is_order =
        b.op != ast::BinaryOp::Eq && b.op != ast::BinaryOp::Ne;
    llvm::Value* order = nullptr;
    if (is_compared_by_parts(type)) {
        const auto place_of = [&](const HirExpr* expr) {
            llvm::Value* place = emit_lvalue_ptr(expr);
            return place != nullptr ? place : emit_referent(expr);
        };
        llvm::Value* lhs = place_of(b.lhs.get());
        llvm::Value* rhs = place_of(b.rhs.get());
        order = emit_compare_at(type, lhs, rhs, is_order);
    } else {
        llvm::Value* lhs = emit_borrow(b.lhs.get());
        llvm::Value* rhs = emit_borrow(b.rhs.get());
        order = emit_compare_values(type, lhs, rhs, is_order);
    }
    if (b.op != ast::BinaryOp::Order)
        return emit_ordering(b.op, order);
    // The variants of `Ordering` are Less, Equal and Greater.
    llvm::Value* sign = builder_.CreateIntrinsic(
        i32_ty_, llvm::Intrinsic::scmp,
        {order, llvm::ConstantInt::get(i32_ty_, 0)});
    llvm::Type* enum_type = lower_type(res_ty);
    llvm::AllocaInst* slot =
        spill(llvm::Constant::getNullValue(enum_type), "order");
    builder_.CreateStore(
        builder_.CreateAdd(sign, llvm::ConstantInt::get(i32_ty_, 1)),
        builder_.CreateStructGEP(enum_type, slot, 0));
    return builder_.CreateLoad(enum_type, slot);
}

llvm::Value* IrEmitter::emit_compare_values(TypeId type, llvm::Value* a,
                                            llvm::Value* b, bool is_order)
{
    if (is_order)
        return emit_binary_values(ast::BinaryOp::Order, type, a, b);
    return builder_.CreateZExt(
        emit_binary_values(ast::BinaryOp::Ne, type, a, b), i32_ty_);
}

llvm::Value* IrEmitter::emit_compare_at(TypeId type, llvm::Value* a,
                                        llvm::Value* b, bool is_order,
                                        llvm::MaybeAlign align)
{
    if (type == hir_.types.string_ty())
        return emit_compare_values(hir_.types.str_ty(), emit_string_view(a),
                                   emit_string_view(b), is_order);
    llvm::Type* lowered = lower_type(type);
    if (lowered->isVoidTy())
        return llvm::ConstantInt::get(i32_ty_, 0);
    if (!is_compared_by_parts(type))
        return emit_compare_values(
            type, builder_.CreateAlignedLoad(lowered, a, align),
            builder_.CreateAlignedLoad(lowered, b, align), is_order);

    const std::string name =
        support::format("__slang_{}_{}", is_order ? "order" : "differ", type);
    llvm::Function* glue = compare_glue_[name];
    if (glue == nullptr) {
        glue = emit_helper_fn(name, i32_ty_, {ptr_ty_, ptr_ty_},
                              [&](llvm::Function* fn) {
                                  // Registered first, for a recursive type.
                                  compare_glue_[name] = fn;
                                  emit_compare_parts(type, fn->getArg(0),
                                                     fn->getArg(1), is_order);
                              });
    }
    return builder_.CreateCall(glue, {a, b});
}

bool IrEmitter::emit_own_comparison(TypeId type, llvm::Value* a, llvm::Value* b,
                                    bool is_order)
{
    const auto& kind = hir_.types.get(type).kind;
    const auto* st = std::get_if<StructType>(&kind);
    const auto* en = std::get_if<EnumType>(&kind);
    if (st == nullptr && en == nullptr)
        return false;
    const std::string method =
        support::format("{}.{}", st != nullptr ? st->name : en->name,
                        is_order ? "op <=>" : "op ==");
    const auto it = fn_map_.find(method);
    if (it == fn_map_.end())
        return false;
    std::vector<llvm::Value*> args{a, b};
    if (fn_meta_.at(method)->allocates)
        args.push_back(llvm::ConstantPointerNull::get(ptr_ty_));
    llvm::Value* result = builder_.CreateCall(it->second, args);
    builder_.CreateRet(
        is_order ? builder_.CreateSub(builder_.CreateExtractValue(result, 0),
                                      llvm::ConstantInt::get(i32_ty_, 1))
                 : builder_.CreateZExt(builder_.CreateNot(result), i32_ty_));
    return true;
}

void IrEmitter::emit_compare_parts(TypeId type, llvm::Value* a, llvm::Value* b,
                                   bool is_order)
{
    if (emit_own_comparison(type, a, b, is_order))
        return;
    const auto& kind = hir_.types.get(type).kind;
    llvm::Type* lowered = lower_type(type);
    const auto compare_member = [&](TypeId part, unsigned at) {
        emit_return_difference(emit_compare_at(
            part, builder_.CreateStructGEP(lowered, a, at),
            builder_.CreateStructGEP(lowered, b, at), is_order));
    };
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const HirStruct& owner = hir_.structs[st->struct_id];
        if (owner.is_packed)
            emit_compare_packed(owner, a, b, is_order);
        for (unsigned i = 0; !owner.is_packed && i < owner.fields.size(); ++i)
            compare_member(owner.fields[i].type, i);
    } else if (const auto* tuple = std::get_if<TupleType>(&kind)) {
        for (unsigned i = 0; i < tuple->elems.size(); ++i)
            compare_member(tuple->elems[i], i);
    } else if (const auto* array = std::get_if<ArrayType>(&kind)) {
        llvm::Value* count = llvm::ConstantInt::get(i64_ty_, array->length);
        emit_compare_elements(array->elem, {a, b}, {count, count}, is_order);
    } else if (const auto* slice = std::get_if<SliceType>(&kind)) {
        llvm::Value* lhs = builder_.CreateLoad(lowered, a);
        llvm::Value* rhs = builder_.CreateLoad(lowered, b);
        emit_compare_elements(slice->elem,
                              {builder_.CreateExtractValue(lhs, 0),
                               builder_.CreateExtractValue(rhs, 0)},
                              {builder_.CreateExtractValue(lhs, 1),
                               builder_.CreateExtractValue(rhs, 1)},
                              is_order);
    } else if (const auto* en = std::get_if<EnumType>(&kind)) {
        // Different variants are never equal; the one declared first is less.
        const auto tag_of = [&](llvm::Value* place) {
            return builder_.CreateLoad(
                i32_ty_, builder_.CreateStructGEP(lowered, place, 0));
        };
        emit_return_difference(
            builder_.CreateSub(tag_of(a), tag_of(b)));
        const auto& variants = hir_.enums[en->enum_id].variants;
        emit_drop_variants(a, lowered, variants.size(), [&](std::size_t v) {
            const auto& payload = variants[v].payload;
            const auto tag = static_cast<std::uint32_t>(v);
            for (std::uint32_t i = 0; i < payload.size(); ++i) {
                llvm::Type* part = lower_type(payload[i]);
                if (part->isVoidTy())
                    continue;
                emit_return_difference(emit_compare_at(
                    payload[i], enum_payload_ptr(a, en->enum_id, tag, i),
                    enum_payload_ptr(b, en->enum_id, tag, i), is_order,
                    payload_align(part)));
            }
        });
    }
    builder_.CreateRet(llvm::ConstantInt::get(i32_ty_, 0));
}

void IrEmitter::emit_compare_packed(const HirStruct& owner, llvm::Value* a,
                                    llvm::Value* b, bool is_order)
{
    llvm::IntegerType* word = packed_word_type(struct_types_[owner.id]);
    llvm::Value* lhs = builder_.CreateAlignedLoad(word, a, llvm::Align(1));
    llvm::Value* rhs = builder_.CreateAlignedLoad(word, b, llvm::Align(1));
    for (std::uint32_t i = 0; i < owner.fields.size(); ++i) {
        const TypeId type = owner.fields[i].type;
        const std::uint32_t offset = packed_offset(hir_, owner, i);
        emit_return_difference(emit_compare_at(
            type, spill(field_of_word(lhs, offset, type), "a"),
            spill(field_of_word(rhs, offset, type), "b"), is_order));
    }
}

void IrEmitter::emit_compare_elements(TypeId elem,
                                      std::array<llvm::Value*, 2> data,
                                      std::array<llvm::Value*, 2> count,
                                      bool is_order)
{
    // A sequence that another one starts with is the smaller of the two.
    llvm::Value* lengths = emit_binary_values(
        ast::BinaryOp::Order, hir_.types.usize_ty(), count[0], count[1]);
    if (!is_order)
        emit_return_difference(lengths);
    llvm::Type* type = lower_type(elem);
    if (!type->isVoidTy()) {
        llvm::Value* limit = builder_.CreateBinaryIntrinsic(
            llvm::Intrinsic::umin, count[0], count[1]);
        auto* head = llvm::BasicBlock::Create(ctx_, "elem.hdr", cur_llvm_fn_);
        auto* body = llvm::BasicBlock::Create(ctx_, "elem.body", cur_llvm_fn_);
        auto* done = llvm::BasicBlock::Create(ctx_, "elem.end", cur_llvm_fn_);
        llvm::AllocaInst* index =
            spill(llvm::ConstantInt::get(i64_ty_, 0), "i");
        builder_.CreateBr(head);
        builder_.SetInsertPoint(head);
        llvm::Value* i = builder_.CreateLoad(i64_ty_, index);
        builder_.CreateCondBr(builder_.CreateICmpULT(i, limit), body, done);
        builder_.SetInsertPoint(body);
        emit_return_difference(
            emit_compare_at(elem, builder_.CreateGEP(type, data[0], {i}),
                            builder_.CreateGEP(type, data[1], {i}), is_order));
        builder_.CreateStore(
            builder_.CreateAdd(i, llvm::ConstantInt::get(i64_ty_, 1)), index);
        builder_.CreateBr(head);
        builder_.SetInsertPoint(done);
    }
    if (is_order)
        emit_return_difference(lengths);
}

void IrEmitter::emit_return_difference(llvm::Value* order)
{
    auto* differ = llvm::BasicBlock::Create(ctx_, "differ", cur_llvm_fn_);
    auto* same = llvm::BasicBlock::Create(ctx_, "same", cur_llvm_fn_);
    builder_.CreateCondBr(
        builder_.CreateICmpNE(order, llvm::ConstantInt::get(i32_ty_, 0)), differ,
        same);
    builder_.SetInsertPoint(differ);
    builder_.CreateRet(order);
    builder_.SetInsertPoint(same);
}

} // namespace slang::codegen
