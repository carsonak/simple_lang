/// @file
/// @brief Expressions that have no file of their own.

#include "calls.hpp"
#include "cleanup.hpp"
#include "channel_emitter.hpp"
#include "formatting.hpp"
#include "relocation.hpp"
#include "packed.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/hir/packed.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

/// @brief Operands that are computed one after the other.
struct IrEmitter::Operands {
    /// @brief Makes room for the operands.
    /// @param count Number of them.
    explicit Operands(std::size_t count)
        : values(count, nullptr), slots(count, nullptr), is_lent(count, false)
    {
    }

    /// @brief Puts an operand in memory, if it is not there yet.
    /// @param emitter Where to add code.
    /// @param index Which one.
    /// @return Its address.
    llvm::Value* lend(IrEmitter& emitter, std::size_t index)
    {
        if (slots[index] == nullptr)
            slots[index] = emitter.spill(values[index], "lent.arg");
        is_lent[index] = true;
        return slots[index];
    }

    std::vector<llvm::Value*> values;     ///< Null while not computed.
    std::vector<llvm::AllocaInst*> slots; ///< Where it is in memory, or null.
    std::vector<bool> is_lent;            ///< Another call got the address.
};

llvm::Value* IrEmitter::emit_expr(const HirExpr* expr)
{
    if (expr == nullptr)
        return nullptr;
    const source::SourceSpan outer = std::exchange(cur_span_, expr->span);
    llvm::Value* value = emit_expr_kind(*expr);
    cur_span_ = outer;
    return value;
}

llvm::Value* IrEmitter::emit_expr_kind(const HirExpr& node)
{
    const HirExpr* const expr = &node;
    return std::visit(
        [this, expr](const auto& e) -> llvm::Value* {
            using T = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<T, HirIntLit>) {
                return emit_int_lit(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirFloatLit>) {
                if (is_bigfloat_type(expr->type)) {
                    return emit_to_bigfloat(
                        llvm::ConstantFP::get(f64_ty_, e.value));
                }
                return llvm::ConstantFP::get(lower_type(expr->type), e.value);
            } else if constexpr (std::is_same_v<T, HirCharLit>) {
                return llvm::ConstantInt::get(i32_ty_, e.codepoint);
            } else if constexpr (std::is_same_v<T, HirStringLit>) {
                return make_slang_str(e.value);
            } else if constexpr (std::is_same_v<T, HirBoolLit>) {
                return llvm::ConstantInt::get(i1_ty_, e.value ? 1 : 0);
            } else if constexpr (std::is_same_v<T, HirLocalRef>) {
                llvm::Value* val = builder_.CreateLoad(
                    local_types_[e.local_id], CleanupEmitter(*this).local_ptr(e.local_id), e.name);
                if (e.is_move)
                    CleanupEmitter(*this).set_flag(local_flags_[e.local_id], false);
                return val;
            } else if constexpr (std::is_same_v<T, HirArgumentRef>) {
                Operands& outer = *operands_[operands_.size() - 2];
                return e.is_lent ? outer.lend(*this, e.index)
                                 : outer.values[e.index];
            } else if constexpr (std::is_same_v<T, HirGlobalRef>) {
                return emit_global_ref(e, expr);
            } else if constexpr (std::is_same_v<T, HirUnary>) {
                return emit_unary(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirBinary>) {
                return emit_binary(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirCast>) {
                return emit_cast(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirCall>) {
                return CallEmitter(*this).emit_call(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirIndex>) {
                llvm::Value* ptr = emit_lvalue_ptr(expr);
                // An element of `()` holds nothing to load; the bounds are
                // still checked above.
                llvm::Type* type = lower_type(expr->type);
                return type->isVoidTy() ? nullptr : builder_.CreateLoad(type, ptr);
            } else if constexpr (std::is_same_v<T, HirSlice>) {
                return emit_slice(e);
            } else if constexpr (std::is_same_v<T, HirField>) {
                if (const HirStruct* owner = packed_owner(hir_, *expr))
                    return PackedEmitter(*this).emit_packed_field(e, *owner, expr->type);
                if (e.auto_deref) {
                    llvm::Value* ptr = emit_lvalue_ptr(expr);
                    return builder_.CreateLoad(lower_type(expr->type), ptr);
                }
                llvm::Value* agg = emit_borrow(e.target.get());
                return builder_.CreateExtractValue(
                    agg, member_slot(e.target->type, e.field_index));
            } else if constexpr (std::is_same_v<T, HirDeref>) {
                llvm::Value* pval = emit_borrow(e.target.get());
                if (const auto* pt = std::get_if<PointerType>(
                        &hir_.types.get(e.target->type).kind)) {
                    if (pt->is_region_fat)
                        pval = emit_checked_fat_ptr(pval, e.check_gen_required);
                }
                return builder_.CreateLoad(lower_type(expr->type), pval);
            } else if constexpr (std::is_same_v<T, HirAddrOf>) {
                return emit_addr_of(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirTry>) {
                return emit_try(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirStructLit>) {
                if (hir_.structs[e.struct_id].is_packed)
                    return PackedEmitter(*this).emit_packed_literal(e);
                llvm::Type* sty = struct_types_[e.struct_id];
                llvm::Value* agg = llvm::Constant::getNullValue(sty);
                const auto vals = emit_operands(e.fields, e.order);
                for (std::uint32_t i = 0; i < vals.size(); ++i) {
                    if (vals[i] != nullptr)
                        agg = builder_.CreateInsertValue(
                            agg, vals[i], member_slot(expr->type, i));
                }
                return agg;
            } else if constexpr (std::is_same_v<T, HirEnumLit>) {
                return emit_enum_lit(e);
            } else if constexpr (std::is_same_v<T, HirArrayLit>) {
                return emit_array_lit(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirTupleLit>) {
                if (e.elements.empty())
                    return nullptr;
                llvm::Type* tty = lower_type(expr->type);
                llvm::Value* agg = llvm::Constant::getNullValue(tty);
                const auto vals = emit_operands(e.elements);
                for (std::uint32_t i = 0; i < vals.size(); ++i)
                    agg = builder_.CreateInsertValue(agg, vals[i], i);
                return agg;
            } else if constexpr (std::is_same_v<T, HirFormatExpr>) {
                return Formatting(*this).emit_format_expr(e);
            } else if constexpr (std::is_same_v<T, HirClosure>) {
                return emit_closure(e);
            } else if constexpr (std::is_same_v<T, HirIf>) {
                return emit_if(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirMatch>) {
                return emit_match(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirSelect>) {
                return ChannelEmitter(*this).emit_select(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirInterfaceValue>) {
                return emit_interface_value(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirBoxAny>) {
                return emit_box_any(e);
            } else if constexpr (std::is_same_v<T, HirUnionWrap>) {
                return emit_union_wrap(e, expr->type);
            } else if constexpr (std::is_same_v<T, HirBlockExpr>) {
                return emit_block_expr(e.label, e.body.get(), expr->type);
            } else if constexpr (std::is_same_v<T, HirRegionExpr>) {
                return emit_region_expr(e, expr->type);
            } else {
                return nullptr;
            }
        },
        expr->kind);
}

void IrEmitter::emit_text_cut(llvm::Value* text, llvm::Value* length,
                              llvm::Value* at)
{
    const auto* known = llvm::dyn_cast<llvm::ConstantInt>(at);
    if (known != nullptr && known->isZero())
        return;
    const auto block = [this](std::string_view name) {
        return llvm::BasicBlock::Create(ctx_, name, cur_llvm_fn_);
    };
    llvm::BasicBlock* look = block("cut.look");
    llvm::BasicBlock* wrong = block("cut.wrong");
    llvm::BasicBlock* fine = block("cut.fine");
    // Every text may be cut at its end, where there is no byte to look at.
    builder_.CreateCondBr(builder_.CreateICmpULT(at, length), look, fine);
    builder_.SetInsertPoint(look);
    llvm::Value* byte = builder_.CreateLoad(
        i8_ty_, builder_.CreateInBoundsGEP(i8_ty_, text, {at}));
    // Only the bytes of a character after its first are 0b10xxxxxx.
    builder_.CreateCondBr(
        builder_.CreateICmpEQ(
            builder_.CreateAnd(byte, llvm::ConstantInt::get(i8_ty_, 0xC0)),
            llvm::ConstantInt::get(i8_ty_, 0x80)),
        wrong, fine);
    builder_.SetInsertPoint(wrong);
    builder_.CreateCall(rt_fn("slang_rt_text_cut", void_ty_,
                              {ptr_ty_, i64_ty_, i64_ty_, ptr_ty_}),
                        {text, length, at, make_global_cstr(place_line())});
    builder_.CreateUnreachable();
    builder_.SetInsertPoint(fine);
}

llvm::Value* IrEmitter::emit_slice(const HirSlice& e)
{
    const auto& tk = hir_.types.get(e.target->type).kind;
    llvm::Value* base_ptr = nullptr;
    llvm::Value* total_len = nullptr;
    llvm::Type* elem_llvm_ty = i8_ty_;
    if (const auto* ar = std::get_if<ArrayType>(&tk)) {
        elem_llvm_ty = storage_type(ar->elem);
        total_len = llvm::ConstantInt::get(i64_ty_, ar->length);
        llvm::Value* arr_ptr = emit_lvalue_ptr(e.target.get());
        if (arr_ptr == nullptr) {
            arr_ptr = emit_referent(e.target.get());
        }
        base_ptr = builder_.CreateGEP(
            lower_type(e.target->type), arr_ptr,
            {llvm::ConstantInt::get(i64_ty_, 0),
             llvm::ConstantInt::get(i64_ty_, 0)});
    } else {
        if (const auto* sl = std::get_if<SliceType>(&tk))
            elem_llvm_ty = storage_type(sl->elem);
        llvm::Value* sv = emit_borrow(e.target.get());
        base_ptr = builder_.CreateExtractValue(sv, 0);
        total_len = builder_.CreateExtractValue(sv, 1);
    }
    // Both bounds must lie in `0..=len`, in order.
    const auto value_of = [&](const HirExpr* at) -> llvm::Value* {
        return at != nullptr ? widen_index(emit_expr(at), at->type) : nullptr;
    };
    llvm::Value* start = value_of(e.start.get());
    llvm::Value* end = value_of(e.end.get());
    const auto bound = [&](llvm::Value* value, llvm::Value* limit) {
        emit_trap_if(emit_past(value, limit, true), diag::Code::RT0011,
                     "slice bounds out of range");
        return builder_.CreateTrunc(value, i64_ty_);
    };
    llvm::Value* hi = end != nullptr ? bound(end, total_len) : total_len;
    llvm::Value* lo = start != nullptr ? bound(start, hi)
                                       : llvm::ConstantInt::get(i64_ty_, 0);
    if (std::holds_alternative<StrType>(tk)) {
        for (llvm::Value* at : {start != nullptr ? lo : nullptr,
                                end != nullptr ? hi : nullptr}) {
            if (at != nullptr)
                emit_text_cut(base_ptr, total_len, at);
        }
    }
    llvm::Value* new_ptr =
        builder_.CreateGEP(elem_llvm_ty, base_ptr, {lo});
    llvm::Value* new_len = builder_.CreateSub(hi, lo);
    llvm::Value* res = llvm::Constant::getNullValue(str_ty_);
    res = builder_.CreateInsertValue(res, new_ptr, 0);
    res = builder_.CreateInsertValue(res, new_len, 1);
    return res;
}

llvm::Value* IrEmitter::emit_addr_of(const HirAddrOf& e, TypeId type)
{
    llvm::Value* raw_ptr = emit_lvalue_ptr(e.target.get());
    if (raw_ptr == nullptr)
        raw_ptr = emit_referent(e.target.get());
    if (const auto* pt = std::get_if<PointerType>(
            &hir_.types.get(type).kind)) {
        if (pt->is_region_fat) {
            llvm::Value* reg =
                builder_.CreateLoad(ptr_ty_, active_region_slot_);
            llvm::Value* gen = builder_.CreateCall(
                rt_fn("slang_rt_region_gen", i64_ty_, {ptr_ty_}),
                {reg});
            llvm::Value* fat = llvm::UndefValue::get(fat_ptr_ty_);
            fat = builder_.CreateInsertValue(fat, raw_ptr, 0);
            fat = builder_.CreateInsertValue(fat, reg, 1);
            fat = builder_.CreateInsertValue(fat, gen, 2);
            return fat;
        }
    }
    return raw_ptr;
}

llvm::Value* IrEmitter::emit_try(const HirTry& e, TypeId type)
{
    const auto* et = std::get_if<EnumType>(
        &hir_.types.get(e.target->type).kind);
    const auto* ret_et = std::get_if<EnumType>(
        &hir_.types.get(cur_hir_fn_->ret_type).kind);
    if (et == nullptr || ret_et == nullptr) {
        report_internal_error(
            "internal error: '?' lowered outside an Option/Result function");
        return nullptr;
    }
    llvm::Value* val = emit_expr(e.target.get());
    llvm::AllocaInst* val_slot = spill(val, "try.val");
    llvm::Value* tag = builder_.CreateExtractValue(val, 0);
    llvm::Value* is_ok = builder_.CreateICmpEQ(
        tag, llvm::ConstantInt::get(i32_ty_, e.ok_tag));
    auto* ok_bb = llvm::BasicBlock::Create(ctx_, "try.ok",
                                           cur_llvm_fn_);
    auto* err_bb = llvm::BasicBlock::Create(ctx_, "try.err",
                                            cur_llvm_fn_);
    builder_.CreateCondBr(is_ok, ok_bb, err_bb);

    builder_.SetInsertPoint(err_bb);
    llvm::Type* fn_ret_ty =
        lower_type(cur_hir_fn_->ret_type);
    // The callee's and caller's enums may differ in layout
    // (Result![A, E] vs Result![B, E]), so rebuild the error.
    llvm::AllocaInst* err_slot = spill(
        llvm::Constant::getNullValue(fn_ret_ty), "try.ret");
    builder_.CreateStore(
        llvm::ConstantInt::get(i32_ty_, e.err_tag),
        builder_.CreateStructGEP(fn_ret_ty, err_slot, 0));
    if (!e.is_option) {
        store_enum_payload(
            err_slot, ret_et->enum_id, e.err_tag, 0,
            load_enum_payload(val_slot, et->enum_id, e.err_tag,
                              0));
    }
    // The error leaves every region block of this function.
    emit_return(Relocation(*this).relocate_for_exit(
        builder_.CreateLoad(fn_ret_ty, err_slot),
        cur_hir_fn_->ret_type, 0));

    builder_.SetInsertPoint(ok_bb);
    if (type == hir_.types.void_ty())
        return nullptr;
    return load_enum_payload(val_slot, et->enum_id, e.ok_tag, 0);
}

llvm::Value* IrEmitter::emit_enum_lit(const HirEnumLit& e)
{
    llvm::Type* ety = enum_types_[e.enum_id];
    const auto payload = emit_operands(e.payload);
    llvm::AllocaInst* slot =
        spill(llvm::Constant::getNullValue(ety), "enum.lit");
    builder_.CreateStore(
        llvm::ConstantInt::get(i32_ty_, e.variant_index),
        builder_.CreateStructGEP(ety, slot, 0));
    for (std::uint32_t i = 0; i < payload.size(); ++i) {
        store_enum_payload(slot, e.enum_id, e.variant_index, i,
                           payload[i]);
    }
    return builder_.CreateLoad(ety, slot);
}

llvm::Value* IrEmitter::emit_array_lit(const HirArrayLit& e, TypeId type)
{
    if (e.repeat != 0) {
        llvm::Type* array_ty = lower_type(type);
        llvm::AllocaInst* slot =
            create_entry_alloca(array_ty, "repeat");
        fill_array(slot, *e.elements.front(), e.repeat, e.each_anew);
        return builder_.CreateLoad(array_ty, slot);
    }
    llvm::Type* aty = lower_type(type);
    llvm::Value* agg = llvm::Constant::getNullValue(aty);
    const auto vals = emit_operands(e.elements);
    for (std::uint32_t i = 0; i < vals.size(); ++i)
        agg = builder_.CreateInsertValue(agg, vals[i], i);
    return agg;
}

llvm::Value* IrEmitter::emit_referent(const HirExpr* expr)
{
    const bool lives_in_block = expr == block_lived_;
    llvm::Value* val = emit_expr(expr);
    if (is_borrowed_value(*expr) || !type_needs_drop(hir_, expr->type))
        return spill(val, "addr.tmp");
    return CleanupEmitter(*this).hold_temporary(val, expr->type, !lives_in_block).first;
}

llvm::Value* IrEmitter::emit_borrow(const HirExpr* expr)
{
    llvm::Value* val = emit_expr(expr);
    if (expr != nullptr && val != nullptr && !is_borrowed_value(*expr) &&
        type_needs_drop(hir_, expr->type)) {
        CleanupEmitter(*this).hold_temporary(val, expr->type);
    }
    return val;
}

llvm::Value* IrEmitter::emit_condition(const HirExpr* expr)
{
    const std::size_t depth = cleanups_.size();
    llvm::Value* val = emit_expr(expr);
    CleanupEmitter(*this).end_statement(depth);
    return val;
}

bool IrEmitter::is_trivial_operand(const HirExpr* expr)
{
    return expr == nullptr ||
           std::holds_alternative<HirLocalRef>(expr->kind) ||
           std::holds_alternative<HirGlobalRef>(expr->kind) ||
           std::holds_alternative<HirIntLit>(expr->kind) ||
           std::holds_alternative<HirFloatLit>(expr->kind) ||
           std::holds_alternative<HirCharLit>(expr->kind) ||
           std::holds_alternative<HirBoolLit>(expr->kind) ||
           std::holds_alternative<HirStringLit>(expr->kind);
}

std::vector<llvm::Value*>
IrEmitter::emit_operands(const std::vector<std::unique_ptr<HirExpr>>& exprs,
                         const std::vector<std::uint32_t>& order)
{
    const auto steps = in_order(order, exprs.size());
    std::size_t last_complex = 0;
    for (std::size_t step = 0; step < steps.size(); ++step) {
        if (!is_trivial_operand(exprs[steps[step]].get()))
            last_complex = step;
    }
    Operands all(exprs.size());
    operands_.push_back(&all);
    std::vector<llvm::AllocaInst*> held;
    for (std::size_t step = 0; step < steps.size(); ++step) {
        const HirExpr* expr = exprs[steps[step]].get();
        llvm::Value* val = emit_expr(expr);
        // A unit value produces nothing but still takes a place.
        if ((val == nullptr || val->getType()->isVoidTy()) &&
            lower_type(expr->type)->isVoidTy())
            val = llvm::ConstantInt::get(i8_ty_, 0);
        if (step < last_complex && val != nullptr &&
            type_needs_drop(hir_, expr->type))
        {
            const auto [slot, flag] = CleanupEmitter(*this).hold_temporary(val, expr->type);
            all.slots[steps[step]] = slot;
            held.push_back(flag);
        }
        all.values[steps[step]] = val;
    }
    operands_.pop_back();
    for (llvm::AllocaInst* flag : held)
        CleanupEmitter(*this).set_flag(flag, false);
    // A default may have changed a value with a mark such as `Cell`.
    for (std::size_t i = 0; i < exprs.size(); ++i) {
        if (all.is_lent[i])
            all.values[i] = builder_.CreateLoad(all.values[i]->getType(),
                                                all.slots[i]);
    }
    return std::move(all.values);
}

} // namespace slang::codegen
