/// @file
/// @brief Coroutines, tasks, and `select`.

#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

void IrEmitter::emit_coro_dual_entry(const HirFunction& fn)
{
    auto* ft = llvm::FunctionType::get(ptr_ty_, {}, false);
    // Made beside its function, so it is shared as that function is.
    auto* coro_fn = llvm::Function::Create(ft, fn_map_.at(fn.name)->getLinkage(),
                                           symbol_name(fn) + "$coro", mod_);
    coro_fn->addFnAttr(llvm::Attribute::PresplitCoroutine);

    auto* entry = llvm::BasicBlock::Create(ctx_, "entry", coro_fn);
    auto* suspend_bb = llvm::BasicBlock::Create(ctx_, "suspend", coro_fn);
    auto* cleanup_bb = llvm::BasicBlock::Create(ctx_, "cleanup", coro_fn);
    auto* exit_bb = llvm::BasicBlock::Create(ctx_, "exit", coro_fn);

    builder_.SetInsertPoint(entry);
    auto* token_ty = llvm::Type::getTokenTy(ctx_);
    auto coro_id_fn = rt_fn("llvm.coro.id", token_ty,
                            {i32_ty_, ptr_ty_, ptr_ty_, ptr_ty_});
    auto coro_size_fn = rt_fn("llvm.coro.size.i64", i64_ty_, {});
    auto coro_begin_fn =
        rt_fn("llvm.coro.begin", ptr_ty_, {token_ty, ptr_ty_});
    auto coro_suspend_fn =
        rt_fn("llvm.coro.suspend", i8_ty_, {token_ty, i1_ty_});
    auto coro_free_fn =
        rt_fn("llvm.coro.free", ptr_ty_, {token_ty, ptr_ty_});
    auto coro_end_fn =
        rt_fn("llvm.coro.end", i1_ty_, {ptr_ty_, i1_ty_, token_ty});
    auto malloc_fn = rt_fn("slang_rt_mem_alloc", ptr_ty_, {i64_ty_});
    auto free_fn = rt_fn("free", void_ty_, {ptr_ty_});

    auto* null_ptr = llvm::ConstantPointerNull::get(ptr_ty_);
    auto* id = builder_.CreateCall(
        coro_id_fn, {llvm::ConstantInt::get(i32_ty_, 0), null_ptr, null_ptr,
                     null_ptr});
    auto* sz = builder_.CreateCall(coro_size_fn, {});
    auto* frame_mem = builder_.CreateCall(malloc_fn, {sz});
    auto* hdl = builder_.CreateCall(coro_begin_fn, {id, frame_mem});

    auto* susp = builder_.CreateCall(
        coro_suspend_fn, {llvm::ConstantTokenNone::get(ctx_),
                          llvm::ConstantInt::getFalse(ctx_)});
    auto* sw = builder_.CreateSwitch(susp, suspend_bb, 2);
    sw->addCase(llvm::ConstantInt::get(i8_ty_, 0), cleanup_bb);
    sw->addCase(llvm::ConstantInt::get(i8_ty_, 1), cleanup_bb);

    builder_.SetInsertPoint(cleanup_bb);
    auto* mem_to_free = builder_.CreateCall(coro_free_fn, {id, hdl});
    builder_.CreateCall(free_fn, {mem_to_free});
    builder_.CreateBr(suspend_bb);

    builder_.SetInsertPoint(suspend_bb);
    builder_.CreateCall(coro_end_fn,
                        {hdl, llvm::ConstantInt::getFalse(ctx_),
                         llvm::ConstantTokenNone::get(ctx_)});
    builder_.CreateBr(exit_bb);

    builder_.SetInsertPoint(exit_bb);
    builder_.CreateRet(hdl);
}

llvm::Value* IrEmitter::emit_coro_spawn(const HirCall& call, TypeId ret)
{
    const bool is_indirect = call.callee_expr != nullptr;
    const bool is_interface = call.callee_name == kInterfaceCall;
    const bool takes_region =
        is_indirect || is_interface ||
        (fn_meta_.at(call.callee_name)->allocates &&
                        call.callee_name != "main");

    // Environment: arguments, region, and the called function value.
    std::vector<llvm::Value*> arg_vals;
    std::vector<llvm::Type*> env_fields;
    llvm::Value* callee = nullptr;
    const auto emit_callee = [&] {
        callee = emit_clone(emit_borrow(call.callee_expr.get()),
                            call.callee_expr->type);
    };
    // The same order as in an ordinary call.
    const bool in_place = is_indirect && is_borrowed_value(*call.callee_expr);
    if (is_indirect && !in_place)
        emit_callee();
    for (llvm::Value* v : emit_operands(call.args, call.order)) {
        arg_vals.push_back(v);
        env_fields.push_back(v->getType());
    }
    if (in_place)
        emit_callee();
    if (takes_region) {
        arg_vals.push_back(emit_region_argument(call));
        env_fields.push_back(ptr_ty_);
    }
    if (is_indirect) {
        arg_vals.push_back(callee);
        env_fields.push_back(closure_ty_);
    }

    const std::string thunk_name =
        support::format("__coro_thunk_{}_{}", call.callee_name, thunk_counter_++);
    auto* thunk_ft = llvm::FunctionType::get(i64_ty_, {ptr_ty_}, false);
    auto* thunk = llvm::Function::Create(
        thunk_ft, llvm::Function::InternalLinkage, thunk_name, mod_);

    llvm::Value* env_ptr = llvm::ConstantPointerNull::get(ptr_ty_);
    llvm::StructType* env_ty = nullptr;
    if (!env_fields.empty()) {
        env_ty = llvm::StructType::create(ctx_, env_fields,
                                          thunk_name + ".env");
        const std::uint64_t sz =
            mod_.getDataLayout().getTypeAllocSize(env_ty);
        env_ptr = builder_.CreateCall(
            rt_fn("slang_rt_mem_alloc", ptr_ty_, {i64_ty_}),
            {llvm::ConstantInt::get(i64_ty_, sz == 0 ? 8 : sz)});
        for (std::uint32_t i = 0; i < arg_vals.size(); ++i) {
            llvm::Value* slot = builder_.CreateStructGEP(env_ty, env_ptr, i);
            builder_.CreateStore(arg_vals[i], slot);
        }
    }

    // Build thunk body in a saved insertion point.
    auto saved_ip = builder_.saveIP();
    auto* tb = llvm::BasicBlock::Create(ctx_, "entry", thunk);
    builder_.SetInsertPoint(tb);
    std::vector<llvm::Value*> call_args;
    if (env_ty != nullptr) {
        llvm::Value* ep = thunk->getArg(0);
        for (std::uint32_t i = 0; i < env_fields.size(); ++i) {
            llvm::Value* slot = builder_.CreateStructGEP(env_ty, ep, i);
            call_args.push_back(builder_.CreateLoad(env_fields[i], slot));
        }
        builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}), {ep});
    }
    llvm::Value* ret_v = nullptr;
    if (is_indirect) {
        llvm::Value* fn_val = call_args.back();
        call_args.pop_back();
        ret_v = emit_indirect_call(fn_val, call_args, ret);
        emit_handle_call("slang_rt_shared_drop", fn_val,
                         call.callee_expr->type);
    } else if (is_interface) {
        ret_v = emit_interface_call(call, call_args);
    } else {
        ret_v = builder_.CreateCall(fn_map_.at(call.callee_name), call_args);
    }
    // encode_word() places its slots in the current function's entry block.
    llvm::Function* const saved_fn = cur_llvm_fn_;
    cur_llvm_fn_ = thunk;
    builder_.CreateRet(encode_word(ret_v, ret));
    cur_llvm_fn_ = saved_fn;
    builder_.restoreIP(saved_ip);

    llvm::Value* task = builder_.CreateCall(
        rt_fn("slang_rt_task_spawn", ptr_ty_, {ptr_ty_, ptr_ty_}),
        {thunk, env_ptr});
    if (env_ty != nullptr) {
        builder_.CreateCall(rt_fn("slang_rt_task_set_env_dtor", void_ty_,
                                  {ptr_ty_, ptr_ty_}),
                            {task, spawn_env_dtor(call, env_ty, thunk_name)});
    }
    if (llvm::Function* dtor = word_dtor(ret)) {
        builder_.CreateCall(rt_fn("slang_rt_task_set_result_dtor", void_ty_,
                                  {ptr_ty_, ptr_ty_}),
                            {task, dtor});
    }
    return task;
}

llvm::Value* IrEmitter::spawn_env_dtor(const HirCall& call,
                                       llvm::StructType* env_ty,
                                       const std::string& thunk_name)
{
    const bool is_indirect = call.callee_expr != nullptr;
    const bool owns_args = is_indirect || std::ranges::any_of(call.args, [&](const auto& a) {
        return type_needs_drop(hir_, a->type);
    });
    if (!owns_args)
        return rt_fn("free", void_ty_, {ptr_ty_}).getCallee();
    return emit_helper_fn(
        thunk_name + ".drop", void_ty_, {ptr_ty_}, [&](llvm::Function* fn) {
            for (unsigned i = 0; i < call.args.size(); ++i) {
                if (type_needs_drop(hir_, call.args[i]->type)) {
                    emit_drop_at(
                        builder_.CreateStructGEP(env_ty, fn->getArg(0), i),
                        call.args[i]->type,
                        llvm::ConstantPointerNull::get(ptr_ty_));
                }
            }
            if (is_indirect) {
                emit_drop_at(builder_.CreateStructGEP(
                                 env_ty, fn->getArg(0),
                                 env_ty->getNumElements() - 1),
                             call.callee_expr->type,
                             llvm::ConstantPointerNull::get(ptr_ty_));
            }
            builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}),
                                {fn->getArg(0)});
            builder_.CreateRetVoid();
        });
}

llvm::Value* IrEmitter::emit_task_wait(llvm::Value* task, TypeId id)
{
    // Results that own memory may be claimed once; plain words may be re-read.
    const char* fn = word_dtor(id) != nullptr ? "slang_rt_task_take"
                                              : "slang_rt_task_wait";
    llvm::Value* word =
        builder_.CreateCall(rt_fn(fn, i64_ty_, {ptr_ty_}), {task});
    emit_require_word(word, id, "waited on a task that was cancelled");
    return decode_word(word, id);
}

llvm::Value* IrEmitter::emit_select(const HirSelect& hs, TypeId res_ty)
{
    llvm::Type* rty = lower_type(res_ty);
    llvm::AllocaInst* result_slot =
        !rty->isVoidTy() ? create_entry_alloca(rty, "sel.res") : nullptr;
    llvm::AllocaInst* val_slot = create_entry_alloca(i64_ty_, "sel.val");
    llvm::AllocaInst* ok_slot = create_entry_alloca(i32_ty_, "sel.ok");

    auto* loop_bb =
        llvm::BasicBlock::Create(ctx_, "sel.loop", cur_llvm_fn_);
    auto* merge_bb =
        llvm::BasicBlock::Create(ctx_, "sel.end", cur_llvm_fn_);

    control_stack_.push_back(ControlTarget{
        .label = {},
        .is_loop = false,
        .break_bb = nullptr,
        .continue_bb = nullptr,
        .yield_bb = merge_bb,
        .result_slot = result_slot,
        .result_ty = rty,
        .cleanup_depth = cleanups_.size(),
    });

    // Like in Go, every operand is evaluated once, before waiting.
    std::vector<llvm::Value*> chans(hs.arms.size(), nullptr);
    std::vector<llvm::Value*> send_words(hs.arms.size(), nullptr);
    for (std::size_t i = 0; i < hs.arms.size(); ++i) {
        const auto& arm = hs.arms[i];
        if (arm.chan != nullptr)
            chans[i] = emit_borrow(arm.chan.get());
        if (arm.kind == HirSelectArmKind::Send) {
            send_words[i] = encode_word(emit_expr(arm.send_val.get()),
                                        arm.send_val->type);
        }
    }
    // Once arm `taken` is chosen, the values of other sends are unused.
    const auto drop_unsent = [&](std::size_t taken) {
        for (std::size_t i = 0; i < hs.arms.size(); ++i) {
            if (i == taken || send_words[i] == nullptr)
                continue;
            if (llvm::Function* dtor = word_dtor(hs.arms[i].elem_type))
                builder_.CreateCall(dtor, {send_words[i]});
        }
    };

    builder_.CreateBr(loop_bb);
    builder_.SetInsertPoint(loop_bb);

    const HirSelectArm* default_arm = nullptr;
    for (std::size_t i = 0; i < hs.arms.size(); ++i) {
        const auto& arm = hs.arms[i];
        if (arm.kind == HirSelectArmKind::Default) {
            default_arm = &arm;
            continue;
        }
        auto* arm_bb =
            llvm::BasicBlock::Create(ctx_, "sel.arm", cur_llvm_fn_);
        auto* next_bb =
            llvm::BasicBlock::Create(ctx_, "sel.next", cur_llvm_fn_);

        llvm::Value* ch = chans[i];
        llvm::Value* ready = nullptr;
        if (arm.kind == HirSelectArmKind::Recv) {
            ready = builder_.CreateCall(
                rt_fn("slang_rt_chan_try_recv", i32_ty_,
                      {ptr_ty_, ptr_ty_, ptr_ty_}),
                {ch, val_slot, ok_slot});
        } else {
            ready = builder_.CreateCall(
                rt_fn("slang_rt_chan_try_send", i32_ty_,
                      {ptr_ty_, i64_ty_}),
                {ch, send_words[i]});
        }
        llvm::Value* cond = builder_.CreateICmpNE(
            ready, llvm::ConstantInt::get(i32_ty_, 0));
        builder_.CreateCondBr(cond, arm_bb, next_bb);

        builder_.SetInsertPoint(arm_bb);
        drop_unsent(i);
        const std::size_t arm_depth = cleanups_.size();
        if (arm.kind == HirSelectArmKind::Recv) {
            if (arm.recv_local != kInvalidLocalId) {
                llvm::Value* raw_v = builder_.CreateLoad(i64_ty_, val_slot);
                if (llvm::Value* v = decode_word(raw_v, arm.elem_type))
                    builder_.CreateStore(v, local_slots_[arm.recv_local]);
                own_local(arm.recv_local,
                          builder_.CreateICmpNE(
                              builder_.CreateLoad(i32_ty_, ok_slot),
                              llvm::ConstantInt::get(i32_ty_, 0)));
            }
            if (arm.ok_local != kInvalidLocalId) {
                llvm::Value* raw_ok = builder_.CreateLoad(i32_ty_, ok_slot);
                llvm::Value* ok_b = builder_.CreateICmpNE(
                    raw_ok, llvm::ConstantInt::get(i32_ty_, 0));
                builder_.CreateStore(ok_b, local_slots_[arm.ok_local]);
            }
        }
        if (arm.body != nullptr)
            emit_block(*arm.body);
        pop_cleanups(arm_depth);
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(merge_bb);

        builder_.SetInsertPoint(next_bb);
    }

    if (default_arm != nullptr) {
        drop_unsent(hs.arms.size());
        if (default_arm->body != nullptr)
            emit_block(*default_arm->body);
        if (builder_.GetInsertBlock()->getTerminator() == nullptr)
            builder_.CreateBr(merge_bb);
    } else {
        builder_.CreateCall(rt_fn("slang_rt_coro_yield", void_ty_, {}),
                            {});
        builder_.CreateBr(loop_bb);
    }

    control_stack_.pop_back();
    builder_.SetInsertPoint(merge_bb);
    return result_slot != nullptr ? builder_.CreateLoad(rty, result_slot)
                                  : nullptr;
}

} // namespace slang::codegen
