/// @file
/// @brief Emits sending, receiving and `select`.

#include "channel_emitter.hpp"

#include "cleanup.hpp"
#include "coroutine_calls.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/runtime/coroutine_layout.h"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace slang::codegen {

using namespace slang::hir;

llvm::AllocaInst* ChannelEmitter::value_slot(TypeId element)
{
    llvm::Type* type = e_.lower_type(element);
    return type->isVoidTy() ? nullptr : e_.create_entry_alloca(type, "channel.value");
}

namespace {
/// @brief The address in @p slot, or a null pointer for a value without size.
llvm::Value* address_of(llvm::Value* slot, llvm::PointerType* type)
{
    return slot != nullptr ? slot : llvm::ConstantPointerNull::get(type);
}
} // namespace

llvm::Value* ChannelEmitter::emit_new(llvm::Value* capacity, TypeId element)
{
    llvm::Type* type = e_.lower_type(element);
    const std::uint64_t size =
        type->isVoidTy()
            ? 0
            : e_.mod_.getDataLayout().getTypeAllocSize(type).getFixedValue();
    llvm::Value* destroy_value = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    if (type_needs_drop(e_.hir_, element))
        destroy_value = CleanupEmitter(e_).region_dtor(element);
    return e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_chan_new", e_.ptr_ty_, {e_.i64_ty_, e_.i64_ty_, e_.ptr_ty_}),
        {capacity, e_.builder_.getInt64(size), destroy_value});
}

void ChannelEmitter::emit_send(llvm::Value* channel, llvm::Value* value, TypeId element)
{
    llvm::AllocaInst* slot = value_slot(element);
    if (slot != nullptr)
        e_.builder_.CreateStore(value, slot);
    (void)CoroutineCalls(e_).emit_operation(
        "slang_rt_chan_send", {channel, address_of(slot, e_.ptr_ty_)}, e_.void_ty_,
        Cancel::Possible, [&] {
            CleanupEmitter(e_).emit_drop_at(slot, element,
                                            llvm::ConstantPointerNull::get(e_.ptr_ty_));
        });
}

llvm::Value* ChannelEmitter::emit_receive_into(llvm::Value* channel, TypeId element,
                                               llvm::Value* slot)
{
    (void)element;
    llvm::Value* has_value = CoroutineCalls(e_).emit_operation(
        "slang_rt_chan_recv", {channel, address_of(slot, e_.ptr_ty_)}, e_.i32_ty_);
    return e_.builder_.CreateIsNotNull(has_value);
}

llvm::Value* ChannelEmitter::emit_receive(llvm::Value* channel, TypeId element)
{
    llvm::AllocaInst* slot = value_slot(element);
    llvm::Value* has_value = emit_receive_into(channel, element, slot);
    e_.emit_trap_if(e_.builder_.CreateNot(has_value), diag::Code::RT0009,
                    "received from a closed channel");
    return slot != nullptr ? e_.builder_.CreateLoad(slot->getAllocatedType(), slot)
                           : nullptr;
}

llvm::Value* ChannelEmitter::emit_try_receive(llvm::Value* channel, TypeId element,
                                              TypeId option)
{
    llvm::IRBuilder<>& b = e_.builder_;
    llvm::AllocaInst* slot = value_slot(element);
    if (slot != nullptr)
        b.CreateStore(llvm::Constant::getNullValue(slot->getAllocatedType()), slot);
    llvm::Value* has_value = b.CreateCall(
        e_.rt_fn("slang_rt_chan_try_recv", e_.i32_ty_, {e_.ptr_ty_, e_.ptr_ty_}),
        {channel, address_of(slot, e_.ptr_ty_)});
    llvm::Value* value =
        slot != nullptr ? b.CreateLoad(slot->getAllocatedType(), slot) : nullptr;
    return e_.emit_option(option, value, b.CreateIsNull(has_value));
}

std::vector<ChannelEmitter::Arm> ChannelEmitter::emit_arms(const HirSelect& select,
                                                           llvm::Value*& arms)
{
    llvm::IRBuilder<>& b = e_.builder_;
    std::vector<Arm> made;
    for (const HirSelectArm& arm : select.arms) {
        if (arm.kind != HirSelectArmKind::Default)
            made.push_back({.hir = &arm, .value = value_slot(arm.elem_type)});
    }
    auto* bytes = llvm::ArrayType::get(e_.i8_ty_, made.size() * SLANG_SELECT_ARM_BYTES);
    llvm::AllocaInst* all = e_.create_entry_alloca(bytes, "select.arms");
    all->setAlignment(llvm::Align(16));
    arms = all;
    for (std::size_t i = 0; i < made.size(); ++i) {
        Arm& arm = made[i];
        const bool is_send = arm.hir->kind == HirSelectArmKind::Send;
        const auto store = [&](llvm::Value* value, std::uint64_t field) {
            b.CreateStore(value, b.CreateConstInBoundsGEP1_64(
                                     e_.i8_ty_, all, i * SLANG_SELECT_ARM_BYTES + field));
        };
        store(e_.emit_borrow(arm.hir->chan.get()), SLANG_SELECT_ARM_CHANNEL);
        store(address_of(arm.value, e_.ptr_ty_), SLANG_SELECT_ARM_VALUE);
        store(b.getInt32(is_send ? 1 : 0), SLANG_SELECT_ARM_IS_SEND);
        arm.fields = b.CreateConstInBoundsGEP1_64(e_.i8_ty_, all,
                                                  i * SLANG_SELECT_ARM_BYTES);
        llvm::Value* value = nullptr;
        if (is_send)
            value = e_.emit_expr(arm.hir->send_val.get());
        if (arm.value != nullptr) // a channel that has ended gives the zero value
            b.CreateStore(is_send ? value
                                  : llvm::Constant::getNullValue(
                                        arm.value->getAllocatedType()),
                          arm.value);
    }
    return made;
}

void ChannelEmitter::drop_unsent(const std::vector<Arm>& arms, const Arm* sent)
{
    for (const Arm& arm : arms) {
        if (arm.hir->kind == HirSelectArmKind::Send && &arm != sent)
            CleanupEmitter(e_).emit_drop_at(arm.value, arm.hir->elem_type,
                                            llvm::ConstantPointerNull::get(e_.ptr_ty_));
    }
}

void ChannelEmitter::bind_received(const Arm& arm)
{
    llvm::IRBuilder<>& b = e_.builder_;
    llvm::Value* has_value = b.CreateIsNotNull(b.CreateLoad(
        e_.i8_ty_,
        b.CreateConstInBoundsGEP1_64(e_.i8_ty_, arm.fields, SLANG_SELECT_ARM_SUCCEEDED)));
    if (arm.hir->ok_local == kInvalidLocalId)
        e_.emit_trap_if(b.CreateNot(has_value), diag::Code::RT0009,
                        "received from a closed channel");
    if (arm.hir->recv_local == kInvalidLocalId) {
        // Nobody takes the value. Without one the place is empty, which drops as nothing.
        CleanupEmitter(e_).emit_drop_at(arm.value, arm.hir->elem_type,
                                        llvm::ConstantPointerNull::get(e_.ptr_ty_));
    } else {
        if (arm.value != nullptr)
            b.CreateStore(b.CreateLoad(arm.value->getAllocatedType(), arm.value),
                          e_.local_slots_[arm.hir->recv_local]);
        CleanupEmitter(e_).own_local(arm.hir->recv_local, has_value);
    }
    if (arm.hir->ok_local != kInvalidLocalId)
        b.CreateStore(has_value, e_.local_slots_[arm.hir->ok_local]);
}

llvm::Value* ChannelEmitter::emit_select(const HirSelect& select, TypeId result)
{
    llvm::IRBuilder<>& b = e_.builder_;
    llvm::Type* type = e_.lower_type(result);
    llvm::AllocaInst* place =
        type->isVoidTy() ? nullptr : e_.create_entry_alloca(type, "select.result");

    // Like in Go, every operand is evaluated once, before waiting.
    llvm::Value* arm_fields = nullptr;
    const std::vector<Arm> arms = emit_arms(select, arm_fields);
    const auto default_arm = std::ranges::find(select.arms, HirSelectArmKind::Default,
                                               &HirSelectArm::kind);
    const bool has_default = default_arm != select.arms.end();
    llvm::Value* chosen = CoroutineCalls(e_).emit_operation(
        "slang_rt_select",
        {arm_fields, b.getInt32(static_cast<std::uint32_t>(arms.size())),
         b.getInt32(has_default ? 1 : 0)},
        e_.i32_ty_, Cancel::Possible, [&] { drop_unsent(arms, nullptr); });

    auto* end_bb = llvm::BasicBlock::Create(e_.ctx_, "select.end", e_.cur_llvm_fn_);
    auto* default_bb =
        llvm::BasicBlock::Create(e_.ctx_, "select.default", e_.cur_llvm_fn_);
    e_.control_stack_.push_back(ControlTarget{
        .label = {},
        .is_loop = false,
        .break_bb = nullptr,
        .continue_bb = nullptr,
        .yield_bb = end_bb,
        .result_slot = place,
        .result_ty = type,
        .cleanup_depth = e_.cleanups_.size(),
    });
    auto* choice =
        b.CreateSwitch(chosen, default_bb, static_cast<unsigned>(arms.size()));
    for (std::size_t i = 0; i < arms.size(); ++i) {
        auto* arm_bb = llvm::BasicBlock::Create(e_.ctx_, "select.arm", e_.cur_llvm_fn_);
        choice->addCase(b.getInt32(static_cast<std::uint32_t>(i)), arm_bb);
        b.SetInsertPoint(arm_bb);
        drop_unsent(arms, &arms[i]);
        const std::size_t depth = e_.cleanups_.size();
        if (arms[i].hir->kind == HirSelectArmKind::Recv)
            bind_received(arms[i]);
        if (arms[i].hir->body != nullptr)
            e_.emit_block(*arms[i].hir->body);
        CleanupEmitter(e_).pop_cleanups(depth);
        if (!e_.is_terminated())
            b.CreateBr(end_bb);
    }
    b.SetInsertPoint(default_bb);
    if (has_default) {
        drop_unsent(arms, nullptr);
        if (default_arm->body != nullptr)
            e_.emit_block(*default_arm->body);
        if (!e_.is_terminated())
            b.CreateBr(end_bb);
    } else {
        b.CreateUnreachable();
    }
    e_.control_stack_.pop_back();
    b.SetInsertPoint(end_bb);
    return place != nullptr ? b.CreateLoad(type, place) : nullptr;
}

} // namespace slang::codegen
