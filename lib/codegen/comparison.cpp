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

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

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
    std::vector<llvm::Value*> places{a, b};
    emit_borrowed_forms(type, places);
    a = places[0];
    b = places[1];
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

std::optional<llvm::Value*>
IrEmitter::emit_operator(TypeId type, std::string_view name,
                         std::vector<llvm::Value*> args)
{
    const auto& kind = hir_.types.get(type).kind;
    const auto* st = std::get_if<StructType>(&kind);
    const auto* en = std::get_if<EnumType>(&kind);
    if (st == nullptr && en == nullptr)
        return std::nullopt;
    const auto it = fn_map_.find(support::format(
        "{}.{}", st != nullptr ? st->name : en->name, name));
    if (it == fn_map_.end())
        return std::nullopt;
    if (fn_meta_.at(it->first)->allocates)
        args.push_back(llvm::ConstantPointerNull::get(ptr_ty_));
    return builder_.CreateCall(it->second, args);
}

void IrEmitter::emit_borrowed_forms(TypeId& type,
                                    std::vector<llvm::Value*>& places)
{
    const TypeId owner = type;
    for (llvm::Value*& place : places) {
        const auto form = emit_operator(owner, "op borrow", {place});
        if (!form.has_value())
            return;
        const auto* st = std::get_if<StructType>(&hir_.types.get(owner).kind);
        const auto* en = std::get_if<EnumType>(&hir_.types.get(owner).kind);
        type = fn_meta_
                   .at(support::format("{}.op borrow",
                                       st != nullptr ? st->name : en->name))
                   ->ret_type;
        place = spill(*form, "form");
    }
}

void IrEmitter::emit_compare_parts(TypeId type, llvm::Value* a, llvm::Value* b,
                                   bool is_order)
{
    if (const auto own =
            emit_operator(type, is_order ? "op <=>" : "op ==", {a, b})) {
        builder_.CreateRet(
            is_order ? builder_.CreateSub(builder_.CreateExtractValue(*own, 0),
                                          llvm::ConstantInt::get(i32_ty_, 1))
                     : builder_.CreateZExt(builder_.CreateNot(*own), i32_ty_));
        return;
    }
    emit_each_part(
        type, {a, b},
        PartVisitor{
            .part =
                [&](TypeId part, const std::vector<llvm::Value*>& at,
                    llvm::MaybeAlign align) {
                    emit_return_difference(
                        emit_compare_at(part, at[0], at[1], is_order, align));
                },
            // Different variants are never equal; the one declared first is less.
            // A sequence that another one starts with is the smaller of the two.
            .count =
                [&](const std::vector<llvm::Value*>& counts) {
                    emit_return_difference(builder_.CreateIntrinsic(
                        i32_ty_, llvm::Intrinsic::ucmp, {counts[0], counts[1]}));
                },
            .is_count_last = is_order,
        });
    builder_.CreateRet(llvm::ConstantInt::get(i32_ty_, 0));
}

void IrEmitter::emit_each_part(TypeId type,
                               const std::vector<llvm::Value*>& places,
                               const PartVisitor& visit)
{
    const auto& kind = hir_.types.get(type).kind;
    llvm::Type* lowered = lower_type(type);
    const auto each = [&](auto&& make) {
        std::vector<llvm::Value*> values;
        for (llvm::Value* place : places)
            values.push_back(make(place));
        return values;
    };
    const auto member = [&](unsigned at) {
        return each([&](llvm::Value* place) {
            return builder_.CreateStructGEP(lowered, place, at);
        });
    };
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const HirStruct& owner = hir_.structs[st->struct_id];
        const auto words = each([&](llvm::Value* place) -> llvm::Value* {
            return owner.is_packed
                       ? builder_.CreateAlignedLoad(packed_word_type(lowered),
                                                    place, llvm::Align(1))
                       : place;
        });
        for (unsigned i = 0; i < owner.fields.size(); ++i) {
            const TypeId part = owner.fields[i].type;
            if (!owner.is_packed) {
                visit.part(part, member(member_slot(type, i)), {});
                continue;
            }
            std::vector<llvm::Value*> copies;
            for (llvm::Value* word : words)
                copies.push_back(spill(
                    field_of_word(word, packed_offset(hir_, owner, i), part),
                    "bits"));
            visit.part(part, copies, {});
        }
    } else if (const auto* tuple = std::get_if<TupleType>(&kind)) {
        for (unsigned i = 0; i < tuple->elems.size(); ++i)
            visit.part(tuple->elems[i], member(i), {});
    } else if (const auto* array = std::get_if<ArrayType>(&kind)) {
        emit_each_element(array->elem, places,
                          llvm::ConstantInt::get(i64_ty_, array->length), visit);
    } else if (const auto* slice = std::get_if<SliceType>(&kind)) {
        std::vector<llvm::Value*> data;
        std::vector<llvm::Value*> counts;
        for (llvm::Value* place : places) {
            llvm::Value* view = builder_.CreateLoad(lowered, place);
            data.push_back(builder_.CreateExtractValue(view, 0));
            counts.push_back(builder_.CreateExtractValue(view, 1));
        }
        if (!visit.is_count_last)
            visit.count(counts);
        llvm::Value* least = counts[0];
        for (std::size_t i = 1; visit.is_count_last && i < counts.size(); ++i)
            least = builder_.CreateBinaryIntrinsic(llvm::Intrinsic::umin, least,
                                                   counts[i]);
        emit_each_element(slice->elem, data, least, visit);
        if (visit.is_count_last)
            visit.count(counts);
    } else if (const auto* en = std::get_if<EnumType>(&kind)) {
        visit.count(each([&](llvm::Value* place) {
            return builder_.CreateLoad(
                i32_ty_, builder_.CreateStructGEP(lowered, place, 0));
        }));
        const auto& variants = hir_.enums[en->enum_id].variants;
        emit_drop_variants(
            places[0], lowered, variants.size(), [&](std::size_t v) {
                const auto& payload = variants[v].payload;
                for (std::uint32_t i = 0; i < payload.size(); ++i) {
                    llvm::Type* part = lower_type(payload[i]);
                    if (part->isVoidTy())
                        continue;
                    visit.part(payload[i], each([&](llvm::Value* place) {
                                   return enum_payload_ptr(
                                       place, en->enum_id,
                                       static_cast<std::uint32_t>(v), i);
                               }),
                               payload_align(part));
                }
            });
    }
}

void IrEmitter::emit_each_element(TypeId elem,
                                  const std::vector<llvm::Value*>& data,
                                  llvm::Value* count, const PartVisitor& visit)
{
    llvm::Type* type = lower_type(elem);
    if (type->isVoidTy())
        return;
    auto* head = llvm::BasicBlock::Create(ctx_, "elem.hdr", cur_llvm_fn_);
    auto* body = llvm::BasicBlock::Create(ctx_, "elem.body", cur_llvm_fn_);
    auto* done = llvm::BasicBlock::Create(ctx_, "elem.end", cur_llvm_fn_);
    llvm::AllocaInst* index = spill(llvm::ConstantInt::get(i64_ty_, 0), "i");
    builder_.CreateBr(head);
    builder_.SetInsertPoint(head);
    llvm::Value* i = builder_.CreateLoad(i64_ty_, index);
    builder_.CreateCondBr(builder_.CreateICmpULT(i, count), body, done);
    builder_.SetInsertPoint(body);
    std::vector<llvm::Value*> places;
    for (llvm::Value* first : data)
        places.push_back(builder_.CreateGEP(type, first, {i}));
    visit.part(elem, places, {});
    builder_.CreateStore(
        builder_.CreateAdd(i, llvm::ConstantInt::get(i64_ty_, 1)), index);
    builder_.CreateBr(head);
    builder_.SetInsertPoint(done);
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
