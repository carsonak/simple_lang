/// @file
/// @brief Coroutines, tasks, and `select`.

#include "coroutines.hpp"
#include "calls.hpp"
#include "cleanup.hpp"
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

void Coroutines::emit_coro_dual_entry(const HirFunction& fn)
{
    auto* ft = llvm::FunctionType::get(e_.ptr_ty_, {}, false);
    // Made beside its function, so it is shared as that function is.
    auto* coro_fn = llvm::Function::Create(ft, e_.fn_map_.at(fn.name)->getLinkage(),
                                           e_.symbol_name(fn) + "$coro", e_.mod_);
    coro_fn->addFnAttr(llvm::Attribute::PresplitCoroutine);

    auto* entry = llvm::BasicBlock::Create(e_.ctx_, "entry", coro_fn);
    auto* suspend_bb = llvm::BasicBlock::Create(e_.ctx_, "suspend", coro_fn);
    auto* cleanup_bb = llvm::BasicBlock::Create(e_.ctx_, "cleanup", coro_fn);
    auto* exit_bb = llvm::BasicBlock::Create(e_.ctx_, "exit", coro_fn);

    e_.builder_.SetInsertPoint(entry);
    auto* token_ty = llvm::Type::getTokenTy(e_.ctx_);
    auto coro_id_fn = e_.rt_fn("llvm.coro.id", token_ty,
                            {e_.i32_ty_, e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_});
    auto coro_size_fn = e_.rt_fn("llvm.coro.size.i64", e_.i64_ty_, {});
    auto coro_begin_fn =
        e_.rt_fn("llvm.coro.begin", e_.ptr_ty_, {token_ty, e_.ptr_ty_});
    auto coro_suspend_fn =
        e_.rt_fn("llvm.coro.suspend", e_.i8_ty_, {token_ty, e_.i1_ty_});
    auto coro_free_fn =
        e_.rt_fn("llvm.coro.free", e_.ptr_ty_, {token_ty, e_.ptr_ty_});
    auto coro_end_fn =
        e_.rt_fn("llvm.coro.end", e_.i1_ty_, {e_.ptr_ty_, e_.i1_ty_, token_ty});
    auto malloc_fn = e_.rt_fn("slang_rt_mem_alloc", e_.ptr_ty_, {e_.i64_ty_});
    auto free_fn = e_.rt_fn("free", e_.void_ty_, {e_.ptr_ty_});

    auto* null_ptr = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    auto* id = e_.builder_.CreateCall(
        coro_id_fn, {llvm::ConstantInt::get(e_.i32_ty_, 0), null_ptr, null_ptr,
                     null_ptr});
    auto* sz = e_.builder_.CreateCall(coro_size_fn, {});
    auto* frame_mem = e_.builder_.CreateCall(malloc_fn, {sz});
    auto* hdl = e_.builder_.CreateCall(coro_begin_fn, {id, frame_mem});

    auto* susp = e_.builder_.CreateCall(
        coro_suspend_fn, {llvm::ConstantTokenNone::get(e_.ctx_),
                          llvm::ConstantInt::getFalse(e_.ctx_)});
    auto* sw = e_.builder_.CreateSwitch(susp, suspend_bb, 2);
    sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 0), cleanup_bb);
    sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 1), cleanup_bb);

    e_.builder_.SetInsertPoint(cleanup_bb);
    auto* mem_to_free = e_.builder_.CreateCall(coro_free_fn, {id, hdl});
    e_.builder_.CreateCall(free_fn, {mem_to_free});
    e_.builder_.CreateBr(suspend_bb);

    e_.builder_.SetInsertPoint(suspend_bb);
    e_.builder_.CreateCall(coro_end_fn,
                        {hdl, llvm::ConstantInt::getFalse(e_.ctx_),
                         llvm::ConstantTokenNone::get(e_.ctx_)});
    e_.builder_.CreateBr(exit_bb);

    e_.builder_.SetInsertPoint(exit_bb);
    e_.builder_.CreateRet(hdl);
}

llvm::Value* Coroutines::emit_coro_spawn(const HirCall& call, TypeId ret)
{
    const bool is_indirect = call.callee_expr != nullptr;
    const bool is_interface = call.callee_name == kInterfaceCall;
    const bool takes_region =
        is_indirect || is_interface ||
        (e_.fn_meta_.at(call.callee_name)->allocates &&
                        call.callee_name != "main");

    // Environment: arguments, region, and the called function value.
    std::vector<llvm::Value*> arg_vals;
    std::vector<llvm::Type*> env_fields;
    llvm::Value* callee = nullptr;
    const auto emit_callee = [&] {
        callee = CleanupEmitter(e_).emit_clone(e_.emit_borrow(call.callee_expr.get()),
                            call.callee_expr->type);
    };
    // The same order as in an ordinary call.
    const bool in_place = is_indirect && is_borrowed_value(*call.callee_expr);
    if (is_indirect && !in_place)
        emit_callee();
    for (llvm::Value* v : e_.emit_operands(call.args, call.order)) {
        arg_vals.push_back(v);
        env_fields.push_back(v->getType());
    }
    if (in_place)
        emit_callee();
    if (takes_region) {
        arg_vals.push_back(CallEmitter(e_).emit_region_argument(call));
        env_fields.push_back(e_.ptr_ty_);
    }
    if (is_indirect) {
        arg_vals.push_back(callee);
        env_fields.push_back(e_.closure_ty_);
    }

    const std::string thunk_name =
        support::format("__coro_thunk_{}_{}", call.callee_name, e_.thunk_counter_++);
    auto* thunk_ft = llvm::FunctionType::get(e_.i64_ty_, {e_.ptr_ty_}, false);
    auto* thunk = llvm::Function::Create(
        thunk_ft, llvm::Function::InternalLinkage, thunk_name, e_.mod_);

    llvm::Value* env_ptr = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    llvm::StructType* env_ty = nullptr;
    if (!env_fields.empty()) {
        env_ty = llvm::StructType::create(e_.ctx_, env_fields,
                                          thunk_name + ".env");
        const std::uint64_t sz =
            e_.mod_.getDataLayout().getTypeAllocSize(env_ty);
        env_ptr = e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_mem_alloc", e_.ptr_ty_, {e_.i64_ty_}),
            {llvm::ConstantInt::get(e_.i64_ty_, sz == 0 ? 8 : sz)});
        for (std::uint32_t i = 0; i < arg_vals.size(); ++i) {
            llvm::Value* slot = e_.builder_.CreateStructGEP(env_ty, env_ptr, i);
            e_.builder_.CreateStore(arg_vals[i], slot);
        }
    }

    // Build thunk body in a saved insertion point.
    auto saved_ip = e_.builder_.saveIP();
    auto* tb = llvm::BasicBlock::Create(e_.ctx_, "entry", thunk);
    e_.builder_.SetInsertPoint(tb);
    std::vector<llvm::Value*> call_args;
    if (env_ty != nullptr) {
        llvm::Value* ep = thunk->getArg(0);
        for (std::uint32_t i = 0; i < env_fields.size(); ++i) {
            llvm::Value* slot = e_.builder_.CreateStructGEP(env_ty, ep, i);
            call_args.push_back(e_.builder_.CreateLoad(env_fields[i], slot));
        }
        e_.builder_.CreateCall(e_.rt_fn("free", e_.void_ty_, {e_.ptr_ty_}), {ep});
    }
    llvm::Value* ret_v = nullptr;
    if (is_indirect) {
        llvm::Value* fn_val = call_args.back();
        call_args.pop_back();
        ret_v = CallEmitter(e_).emit_indirect_call(fn_val, call_args, ret);
        CleanupEmitter(e_).emit_handle_call("slang_rt_shared_drop", fn_val,
                         call.callee_expr->type);
    } else if (is_interface) {
        ret_v = e_.emit_interface_call(call, call_args);
    } else {
        ret_v = e_.builder_.CreateCall(e_.fn_map_.at(call.callee_name), call_args);
    }
    // encode_word() places its slots in the current function's entry block.
    llvm::Function* const saved_fn = e_.cur_llvm_fn_;
    e_.cur_llvm_fn_ = thunk;
    e_.builder_.CreateRet(e_.encode_word(ret_v, ret));
    e_.cur_llvm_fn_ = saved_fn;
    e_.builder_.restoreIP(saved_ip);

    llvm::Value* task = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_task_spawn", e_.ptr_ty_, {e_.ptr_ty_, e_.ptr_ty_}),
        {thunk, env_ptr});
    if (env_ty != nullptr) {
        e_.builder_.CreateCall(e_.rt_fn("slang_rt_task_set_env_dtor", e_.void_ty_,
                                  {e_.ptr_ty_, e_.ptr_ty_}),
                            {task, spawn_env_dtor(call, env_ty, thunk_name)});
    }
    if (llvm::Function* dtor = e_.word_dtor(ret)) {
        e_.builder_.CreateCall(e_.rt_fn("slang_rt_task_set_result_dtor", e_.void_ty_,
                                  {e_.ptr_ty_, e_.ptr_ty_}),
                            {task, dtor});
    }
    return task;
}

llvm::Value* Coroutines::spawn_env_dtor(const HirCall& call,
                                       llvm::StructType* env_ty,
                                       const std::string& thunk_name)
{
    const bool is_indirect = call.callee_expr != nullptr;
    const bool owns_args = is_indirect || std::ranges::any_of(call.args, [&](const auto& a) {
        return type_needs_drop(e_.hir_, a->type);
    });
    if (!owns_args)
        return e_.rt_fn("free", e_.void_ty_, {e_.ptr_ty_}).getCallee();
    return e_.emit_helper_fn(
        thunk_name + ".drop", e_.void_ty_, {e_.ptr_ty_}, [&](llvm::Function* fn) {
            for (unsigned i = 0; i < call.args.size(); ++i) {
                if (type_needs_drop(e_.hir_, call.args[i]->type)) {
                    CleanupEmitter(e_).emit_drop_at(
                        e_.builder_.CreateStructGEP(env_ty, fn->getArg(0), i),
                        call.args[i]->type,
                        llvm::ConstantPointerNull::get(e_.ptr_ty_));
                }
            }
            if (is_indirect) {
                CleanupEmitter(e_).emit_drop_at(e_.builder_.CreateStructGEP(
                                 env_ty, fn->getArg(0),
                                 env_ty->getNumElements() - 1),
                             call.callee_expr->type,
                             llvm::ConstantPointerNull::get(e_.ptr_ty_));
            }
            e_.builder_.CreateCall(e_.rt_fn("free", e_.void_ty_, {e_.ptr_ty_}),
                                {fn->getArg(0)});
            e_.builder_.CreateRetVoid();
        });
}

llvm::Value* Coroutines::emit_task_wait(llvm::Value* task, TypeId id)
{
    // Results that own memory may be claimed once; plain words may be re-read.
    const char* fn = e_.word_dtor(id) != nullptr ? "slang_rt_task_take"
                                              : "slang_rt_task_wait";
    llvm::Value* word =
        e_.builder_.CreateCall(e_.rt_fn(fn, e_.i64_ty_, {e_.ptr_ty_}), {task});
    e_.emit_require_word(word, id, "waited on a task that was cancelled");
    return e_.decode_word(word, id);
}

llvm::Value* Coroutines::emit_select(const HirSelect& hs, TypeId res_ty)
{
    llvm::Type* rty = e_.lower_type(res_ty);
    llvm::AllocaInst* result_slot =
        !rty->isVoidTy() ? e_.create_entry_alloca(rty, "sel.res") : nullptr;
    llvm::AllocaInst* val_slot = e_.create_entry_alloca(e_.i64_ty_, "sel.val");
    llvm::AllocaInst* ok_slot = e_.create_entry_alloca(e_.i32_ty_, "sel.ok");

    auto* loop_bb =
        llvm::BasicBlock::Create(e_.ctx_, "sel.loop", e_.cur_llvm_fn_);
    auto* merge_bb =
        llvm::BasicBlock::Create(e_.ctx_, "sel.end", e_.cur_llvm_fn_);

    e_.control_stack_.push_back(ControlTarget{
        .label = {},
        .is_loop = false,
        .break_bb = nullptr,
        .continue_bb = nullptr,
        .yield_bb = merge_bb,
        .result_slot = result_slot,
        .result_ty = rty,
        .cleanup_depth = e_.cleanups_.size(),
    });

    // Like in Go, every operand is evaluated once, before waiting.
    std::vector<llvm::Value*> chans(hs.arms.size(), nullptr);
    std::vector<llvm::Value*> send_words(hs.arms.size(), nullptr);
    for (std::size_t i = 0; i < hs.arms.size(); ++i) {
        const auto& arm = hs.arms[i];
        if (arm.chan != nullptr)
            chans[i] = e_.emit_borrow(arm.chan.get());
        if (arm.kind == HirSelectArmKind::Send) {
            send_words[i] = e_.encode_word(e_.emit_expr(arm.send_val.get()),
                                        arm.send_val->type);
        }
    }
    // Once arm `taken` is chosen, the values of other sends are unused.
    const auto drop_unsent = [&](std::size_t taken) {
        for (std::size_t i = 0; i < hs.arms.size(); ++i) {
            if (i == taken || send_words[i] == nullptr)
                continue;
            if (llvm::Function* dtor = e_.word_dtor(hs.arms[i].elem_type))
                e_.builder_.CreateCall(dtor, {send_words[i]});
        }
    };

    e_.builder_.CreateBr(loop_bb);
    e_.builder_.SetInsertPoint(loop_bb);

    const HirSelectArm* default_arm = nullptr;
    for (std::size_t i = 0; i < hs.arms.size(); ++i) {
        const auto& arm = hs.arms[i];
        if (arm.kind == HirSelectArmKind::Default) {
            default_arm = &arm;
            continue;
        }
        auto* arm_bb =
            llvm::BasicBlock::Create(e_.ctx_, "sel.arm", e_.cur_llvm_fn_);
        auto* next_bb =
            llvm::BasicBlock::Create(e_.ctx_, "sel.next", e_.cur_llvm_fn_);

        llvm::Value* ch = chans[i];
        llvm::Value* ready = nullptr;
        if (arm.kind == HirSelectArmKind::Recv) {
            ready = e_.builder_.CreateCall(
                e_.rt_fn("slang_rt_chan_try_recv", e_.i32_ty_,
                      {e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_}),
                {ch, val_slot, ok_slot});
        } else {
            ready = e_.builder_.CreateCall(
                e_.rt_fn("slang_rt_chan_try_send", e_.i32_ty_,
                      {e_.ptr_ty_, e_.i64_ty_}),
                {ch, send_words[i]});
        }
        llvm::Value* cond = e_.builder_.CreateICmpNE(
            ready, llvm::ConstantInt::get(e_.i32_ty_, 0));
        e_.builder_.CreateCondBr(cond, arm_bb, next_bb);

        e_.builder_.SetInsertPoint(arm_bb);
        drop_unsent(i);
        const std::size_t arm_depth = e_.cleanups_.size();
        if (arm.kind == HirSelectArmKind::Recv) {
            if (arm.recv_local != kInvalidLocalId) {
                llvm::Value* raw_v = e_.builder_.CreateLoad(e_.i64_ty_, val_slot);
                if (llvm::Value* v = e_.decode_word(raw_v, arm.elem_type))
                    e_.builder_.CreateStore(v, e_.local_slots_[arm.recv_local]);
                CleanupEmitter(e_).own_local(arm.recv_local,
                          e_.builder_.CreateICmpNE(
                              e_.builder_.CreateLoad(e_.i32_ty_, ok_slot),
                              llvm::ConstantInt::get(e_.i32_ty_, 0)));
            }
            if (arm.ok_local != kInvalidLocalId) {
                llvm::Value* raw_ok = e_.builder_.CreateLoad(e_.i32_ty_, ok_slot);
                llvm::Value* ok_b = e_.builder_.CreateICmpNE(
                    raw_ok, llvm::ConstantInt::get(e_.i32_ty_, 0));
                e_.builder_.CreateStore(ok_b, e_.local_slots_[arm.ok_local]);
            }
        }
        if (arm.body != nullptr)
            e_.emit_block(*arm.body);
        CleanupEmitter(e_).pop_cleanups(arm_depth);
        if (e_.builder_.GetInsertBlock()->getTerminator() == nullptr)
            e_.builder_.CreateBr(merge_bb);

        e_.builder_.SetInsertPoint(next_bb);
    }

    if (default_arm != nullptr) {
        drop_unsent(hs.arms.size());
        if (default_arm->body != nullptr)
            e_.emit_block(*default_arm->body);
        if (e_.builder_.GetInsertBlock()->getTerminator() == nullptr)
            e_.builder_.CreateBr(merge_bb);
    } else {
        e_.builder_.CreateCall(e_.rt_fn("slang_rt_coro_yield", e_.void_ty_, {}),
                            {});
        e_.builder_.CreateBr(loop_bb);
    }

    e_.control_stack_.pop_back();
    e_.builder_.SetInsertPoint(merge_bb);
    return result_slot != nullptr ? e_.builder_.CreateLoad(rty, result_slot)
                                  : nullptr;
}

} // namespace slang::codegen
