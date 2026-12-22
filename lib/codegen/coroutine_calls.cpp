/// @file
/// @brief Emits calls, waits and yields of coroutine functions.

#include "coroutine_calls.hpp"

#include "coro_loops.hpp"
#include "coroutine_frame.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/runtime/coroutine_layout.h"

#include <llvm/IR/DerivedTypes.h>

namespace slang::codegen {

using namespace slang::hir;

void CoroutineCalls::emit_stop()
{
    auto suspend = e_.rt_fn("llvm.coro.suspend", e_.i8_ty_,
                            {llvm::Type::getTokenTy(e_.ctx_), e_.i1_ty_});
    auto* resumed = llvm::BasicBlock::Create(e_.ctx_, "coro.resumed", e_.cur_llvm_fn_);
    llvm::Value* next = e_.builder_.CreateCall(
        suspend, {llvm::ConstantTokenNone::get(e_.ctx_), e_.builder_.getFalse()});
    auto* choice = e_.builder_.CreateSwitch(next, e_.coro_suspend_bb_, 2);
    choice->addCase(e_.builder_.getInt8(0), resumed);
    choice->addCase(e_.builder_.getInt8(1), e_.coro_free_bb_);
    e_.builder_.SetInsertPoint(resumed);
}

void CoroutineCalls::leave_if(llvm::Value* is_cancelled,
                              llvm::function_ref<void()> on_cancel)
{
    auto* leave = llvm::BasicBlock::Create(e_.ctx_, "coro.cancelled", e_.cur_llvm_fn_);
    auto* go_on = llvm::BasicBlock::Create(e_.ctx_, "coro.go_on", e_.cur_llvm_fn_);
    e_.builder_.CreateCondBr(is_cancelled, leave, go_on);
    e_.builder_.SetInsertPoint(leave);
    CoroutineFrame(e_).emit_leave_cancelled(on_cancel);
    e_.builder_.SetInsertPoint(go_on);
}

void CoroutineCalls::emit_run_child(llvm::Value* child, Cancel cancel)
{
    llvm::IRBuilder<>& b = e_.builder_;
    CoroutineFrame frame(e_);
    const auto store = [&](llvm::Value* value, llvm::Value* base, std::uint64_t offset) {
        b.CreateStore(value, b.CreateConstInBoundsGEP1_64(e_.i8_ty_, base, offset));
    };
    llvm::Value* task = frame.load_task();
    store(e_.coro_header_, child, SLANG_FRAME_CALLER);
    store(task, child, SLANG_FRAME_TASK);
    store(child, task, SLANG_TASK_FRAME);
    store(b.getInt32(SLANG_STOP_SWITCH_FRAME), task, SLANG_TASK_STOP_REASON);
    // This function is not on the stack while the other one runs: traces find it here.
    if (const llvm::DebugLoc place = b.getCurrentDebugLocation())
        b.CreateStore(b.getInt32(place.getLine()),
                      frame.header_field(SLANG_FRAME_CALL_LINE));
    emit_stop();

    llvm::Value* handle = b.CreateLoad(
        e_.ptr_ty_, b.CreateConstInBoundsGEP1_64(e_.i8_ty_, child, SLANG_FRAME_HANDLE));
    b.CreateCall(e_.rt_fn("llvm.coro.destroy", e_.void_ty_, {e_.ptr_ty_}), {handle});
    if (cancel == Cancel::Possible) {
        llvm::Value* mark = b.CreateLoad(
            e_.i32_ty_, frame.header_field(SLANG_FRAME_CALLEE_WAS_CANCELLED));
        leave_if(b.CreateIsNotNull(mark), nullptr);
    }
}

llvm::Value* CoroutineCalls::emit_call(const std::string& callee_name,
                                       const std::vector<llvm::Value*>& args,
                                       TypeId result, Cancel cancel)
{
    llvm::Type* type = e_.lower_type(result);
    llvm::Value* place = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    if (!type->isVoidTy())
        place = e_.create_entry_alloca(type, "call.result");
    std::vector<llvm::Value*> all{place};
    all.insert(all.end(), args.begin(), args.end());
    llvm::Value* child =
        e_.builder_.CreateCall(e_.coro_fn_map_.at(callee_name), all, "call.frame");
    emit_run_child(child, cancel);
    return type->isVoidTy() ? nullptr : e_.builder_.CreateLoad(type, place);
}

llvm::Value* CoroutineCalls::emit_operation(std::string_view name,
                                            const std::vector<llvm::Value*>& args,
                                            llvm::Type* result, Cancel cancel,
                                            llvm::function_ref<void()> on_cancel)
{
    llvm::IRBuilder<>& b = e_.builder_;
    std::vector<llvm::Type*> types;
    for (llvm::Value* arg : args)
        types.push_back(arg->getType());
    if (!e_.in_coro_) {
        llvm::Value* value = b.CreateCall(e_.rt_fn(name, result, types), args);
        return result->isVoidTy() ? nullptr : value;
    }

    if (e_.coro_operation_ == nullptr) { // a function waits for one thing at a time
        e_.coro_operation_ = e_.create_entry_alloca(
            llvm::ArrayType::get(e_.i8_ty_, SLANG_WAIT_OPERATION_BYTES), "coro.operation");
        e_.coro_operation_->setAlignment(llvm::Align(16));
    }
    std::vector<llvm::Value*> start_args{e_.coro_operation_,
                                         CoroutineFrame(e_).load_task()};
    start_args.insert(start_args.end(), args.begin(), args.end());
    types.insert(types.begin(), {e_.ptr_ty_, e_.ptr_ty_});
    llvm::Value* must_stop = b.CreateCall(
        e_.rt_fn(std::string(name) + "_start", e_.i32_ty_, types), start_args);
    auto* stop_bb = llvm::BasicBlock::Create(e_.ctx_, "operation.stop", e_.cur_llvm_fn_);
    auto* finish_bb =
        llvm::BasicBlock::Create(e_.ctx_, "operation.finish", e_.cur_llvm_fn_);
    b.CreateCondBr(b.CreateIsNotNull(must_stop), stop_bb, finish_bb);
    b.SetInsertPoint(stop_bb);
    emit_stop();
    b.CreateBr(finish_bb);

    b.SetInsertPoint(finish_bb);
    llvm::Value* place = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    if (!result->isVoidTy())
        place = e_.create_entry_alloca(result, "operation.result");
    llvm::Value* was_cancelled = b.CreateCall(
        e_.rt_fn(std::string(name) + "_finish", e_.i32_ty_, {e_.ptr_ty_, e_.ptr_ty_}),
        {e_.coro_operation_, place});
    if (cancel == Cancel::Possible)
        leave_if(b.CreateIsNotNull(was_cancelled), on_cancel);
    return result->isVoidTy() ? nullptr : b.CreateLoad(result, place);
}

void CoroutineCalls::emit_yield()
{
    llvm::IRBuilder<>& b = e_.builder_;
    if (!e_.in_coro_) {
        b.CreateCall(e_.rt_fn("slang_rt_coro_yield", e_.void_ty_, {}), {});
        return;
    }
    b.CreateStore(b.getInt32(SLANG_STOP_YIELDS),
                  b.CreateConstInBoundsGEP1_64(e_.i8_ty_, CoroutineFrame(e_).load_task(),
                                               SLANG_TASK_STOP_REASON));
    emit_stop();
    llvm::Value* is_cancelled = b.CreateCall(
        e_.rt_fn("slang_rt_coro_is_cancelled", e_.i32_ty_, {e_.ptr_ty_}),
        {e_.coro_header_});
    leave_if(b.CreateIsNotNull(is_cancelled), nullptr);
}

llvm::GlobalVariable* CoroutineCalls::fn_descriptor(const std::string& name,
                                                    llvm::Constant* plain,
                                                    llvm::Constant* coro,
                                                    bool may_suspend)
{
    const std::string symbol = "__slang_fndesc_" + name;
    if (auto* existing = e_.mod_.getNamedGlobal(symbol))
        return existing;
    llvm::Constant* none = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    auto* type = llvm::StructType::get(e_.ctx_, {e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_});
    auto* value = llvm::ConstantStruct::get(
        type, {plain != nullptr ? plain : none,
               coro != nullptr && may_suspend ? coro : none,
               coro != nullptr ? coro : none});
    return new llvm::GlobalVariable(e_.mod_, type, /*isConstant=*/true,
                                    llvm::GlobalValue::InternalLinkage, value, symbol);
}

llvm::Value* CoroutineCalls::emit_indirect_call(llvm::Value* fn_val,
                                                const std::vector<llvm::Value*>& args,
                                                TypeId result, bool starts_task)
{
    std::vector<llvm::Value*> all{e_.builder_.CreateExtractValue(fn_val, 1)};
    all.insert(all.end(), args.begin(), args.end());
    return emit_descriptor_call(e_.builder_.CreateExtractValue(fn_val, 0), all, result,
                                starts_task);
}

llvm::Value* CoroutineCalls::emit_descriptor_call(llvm::Value* descriptor,
                                                  const std::vector<llvm::Value*>& args,
                                                  TypeId result, bool starts_task)
{
    llvm::IRBuilder<>& b = e_.builder_;
    auto* layout = llvm::StructType::get(e_.ctx_, {e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_});
    const auto entry = [&](unsigned index) {
        return b.CreateLoad(e_.ptr_ty_, b.CreateStructGEP(layout, descriptor, index));
    };
    llvm::Type* type = e_.lower_type(result);
    std::vector<llvm::Type*> params;
    for (llvm::Value* arg : args)
        params.push_back(arg->getType());
    auto* plain_type = llvm::FunctionType::get(type, params, false);
    if (!e_.in_coro_)
        return b.CreateCall(plain_type, entry(0), args);

    llvm::Value* place = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    if (!type->isVoidTy())
        place = e_.create_entry_alloca(type, "call.result");
    auto* coro_bb = llvm::BasicBlock::Create(e_.ctx_, "call.coro", e_.cur_llvm_fn_);
    auto* plain_bb = llvm::BasicBlock::Create(e_.ctx_, "call.plain", e_.cur_llvm_fn_);
    auto* done_bb = llvm::BasicBlock::Create(e_.ctx_, "call.done", e_.cur_llvm_fn_);
    llvm::Value* coro = entry(starts_task ? 2 : 1);
    b.CreateCondBr(b.CreateIsNull(coro), plain_bb, coro_bb);

    b.SetInsertPoint(plain_bb);
    llvm::Value* value = b.CreateCall(plain_type, entry(0), args);
    if (!type->isVoidTy())
        b.CreateStore(value, place);
    b.CreateBr(done_bb);

    b.SetInsertPoint(coro_bb);
    params.insert(params.begin(), e_.ptr_ty_);
    std::vector<llvm::Value*> all{place};
    all.insert(all.end(), args.begin(), args.end());
    emit_run_child(b.CreateCall(llvm::FunctionType::get(e_.ptr_ty_, params, false), coro,
                                all, "call.frame"),
                   Cancel::Possible);
    b.CreateBr(done_bb);

    b.SetInsertPoint(done_bb);
    return type->isVoidTy() ? nullptr : b.CreateLoad(type, place);
}

CoroutineCalls::LoopCheck CoroutineCalls::begin_loop_check()
{
    const LoopCheck check{
        .yield = llvm::BasicBlock::Create(e_.ctx_, "for.yield", e_.cur_llvm_fn_),
        .turn = llvm::BasicBlock::Create(e_.ctx_, "for.turn", e_.cur_llvm_fn_),
    };
    llvm::Value* stop = e_.builder_.CreateCall(
        e_.rt_fn(kShouldYieldFn, e_.i32_ty_, {e_.ptr_ty_}), {e_.coro_header_});
    e_.builder_.CreateCondBr(e_.builder_.CreateIsNotNull(stop), check.yield, check.turn);
    e_.builder_.SetInsertPoint(check.turn);
    return check;
}

void CoroutineCalls::finish_loop_check(const LoopCheck& check)
{
    const llvm::IRBuilderBase::InsertPointGuard back(e_.builder_);
    e_.builder_.SetInsertPoint(check.yield);
    emit_yield();
    if (!e_.is_terminated())
        e_.builder_.CreateBr(check.turn);
}

} // namespace slang::codegen
