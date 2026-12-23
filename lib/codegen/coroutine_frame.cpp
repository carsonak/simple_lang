/// @file
/// @brief Ramp, cancelled ends, and the final stop of coroutine functions.

#include "coroutine_frame.hpp"

#include "cleanup.hpp"
#include "coroutine_temporaries.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/hir/items.hpp"
#include "slang/runtime/coroutine_layout.h"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>

#include <utility>

namespace slang::codegen {

using namespace slang::hir;

namespace {
/// Alignment of frames, which every type of the language fits.
constexpr std::uint64_t kFrameAlign = 16;
} // namespace

llvm::Value* CoroutineFrame::header_field(std::uint64_t offset)
{
    return e_.builder_.CreateConstInBoundsGEP1_64(e_.i8_ty_, e_.coro_header_, offset);
}

llvm::Value* CoroutineFrame::load_task()
{
    return e_.builder_.CreateLoad(e_.ptr_ty_, header_field(SLANG_FRAME_TASK));
}

void CoroutineFrame::emit_suspend(bool is_final, llvm::BasicBlock* resumed)
{
    auto suspend = e_.rt_fn("llvm.coro.suspend", e_.i8_ty_,
                            {llvm::Type::getTokenTy(e_.ctx_), e_.i1_ty_});
    llvm::Value* next = e_.builder_.CreateCall(
        suspend, {llvm::ConstantTokenNone::get(e_.ctx_), e_.builder_.getInt1(is_final)});
    // Neither resumed nor destroyed: this is the way out that gives the thread back.
    auto* choice = e_.builder_.CreateSwitch(next, e_.coro_suspend_bb_, 2);
    if (resumed != nullptr)
        choice->addCase(e_.builder_.getInt8(0), resumed);
    choice->addCase(e_.builder_.getInt8(1), e_.coro_free_bb_);
}

llvm::Value* CoroutineFrame::emit_ramp(std::string_view name)
{
    llvm::IRBuilder<>& b = e_.builder_;
    auto* token = llvm::Type::getTokenTy(e_.ctx_);
    auto* none = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    auto* entry = b.GetInsertBlock();
    auto* alloc_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.alloc", e_.cur_llvm_fn_);
    auto* begin_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.begin", e_.cur_llvm_fn_);

    e_.coro_id_ = b.CreateCall(
        e_.rt_fn("llvm.coro.id", token, {e_.i32_ty_, e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_}),
        {b.getInt32(kFrameAlign), e_.coro_header_, none, none});
    llvm::Value* needs_memory =
        b.CreateCall(e_.rt_fn("llvm.coro.alloc", e_.i1_ty_, {token}), {e_.coro_id_});
    b.CreateCondBr(needs_memory, alloc_bb, begin_bb);

    b.SetInsertPoint(alloc_bb);
    llvm::Value* size = b.CreateCall(e_.rt_fn("llvm.coro.size.i64", e_.i64_ty_, {}), {});
    llvm::Value* memory = b.CreateCall(
        e_.rt_fn("slang_rt_coro_alloc", e_.ptr_ty_, {e_.i64_ty_}), {size});
    b.CreateBr(begin_bb);

    b.SetInsertPoint(begin_bb);
    auto* block = b.CreatePHI(e_.ptr_ty_, 2, "coro.memory");
    block->addIncoming(none, entry);
    block->addIncoming(memory, alloc_bb);
    llvm::Value* handle = b.CreateCall(
        e_.rt_fn("llvm.coro.begin", e_.ptr_ty_, {token, e_.ptr_ty_}), {e_.coro_id_, block},
        "coro.handle");
    // Not before this: what is stored earlier does not reach the frame.
    b.CreateStore(handle, header_field(SLANG_FRAME_HANDLE));
    b.CreateStore(none, header_field(SLANG_FRAME_CALLER));
    b.CreateStore(e_.make_global_cstr(name), header_field(SLANG_FRAME_FUNCTION_NAME));
    b.CreateStore(b.getInt32(0), header_field(SLANG_FRAME_CALLEE_WAS_CANCELLED));
    b.CreateStore(b.getInt32(0), header_field(SLANG_FRAME_CALL_LINE));
    return handle;
}

void CoroutineFrame::begin(llvm::Function& fn, std::string_view name,
                           llvm::function_ref<void()> store_arguments)
{
    llvm::IRBuilder<>& b = e_.builder_;
    fn.addFnAttr(llvm::Attribute::PresplitCoroutine);
    e_.in_coro_ = true;
    e_.cur_llvm_fn_ = &fn;
    e_.coro_result_ = fn.getArg(0);
    e_.coro_end_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.end", &fn);
    e_.coro_free_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.free", &fn);
    e_.coro_suspend_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.suspend", &fn);

    e_.coro_header_ = e_.create_entry_alloca(
        llvm::ArrayType::get(e_.i8_ty_, SLANG_FRAME_HEADER_BYTES), "coro.header");
    e_.coro_header_->setAlignment(llvm::Align(kFrameAlign));
    e_.coro_handle_ = emit_ramp(name);
    store_arguments();

    auto* start_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.start", &fn);
    auto* first_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.first", &fn);
    auto* cancelled_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.never_begun", &fn);
    auto* body_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.body", &fn);
    emit_suspend(/*is_final=*/false, start_bb);

    // Only the first function of a task may find it cancelled here; a caller has just run.
    b.SetInsertPoint(start_bb);
    llvm::Value* caller = b.CreateLoad(e_.ptr_ty_, header_field(SLANG_FRAME_CALLER));
    b.CreateCondBr(b.CreateIsNull(caller), first_bb, body_bb);
    b.SetInsertPoint(first_bb);
    llvm::Value* is_cancelled = b.CreateCall(
        e_.rt_fn("slang_rt_coro_is_cancelled", e_.i32_ty_, {e_.ptr_ty_}),
        {e_.coro_header_});
    b.CreateCondBr(b.CreateIsNotNull(is_cancelled), cancelled_bb, body_bb);
    b.SetInsertPoint(cancelled_bb);
    e_.coro_has_begun_ = false;
    emit_leave_cancelled(nullptr);
    e_.coro_has_begun_ = true;

    b.SetInsertPoint(body_bb);
}

void CoroutineFrame::emit_return(llvm::Value* value)
{
    if (value != nullptr && !value->getType()->isVoidTy())
        e_.builder_.CreateStore(value, e_.coro_result_);
    e_.builder_.CreateBr(e_.coro_end_bb_);
}

void CoroutineFrame::emit_leave_cancelled(llvm::function_ref<void()> before_cleanups)
{
    const auto tell_runtime = [&](const char* what) {
        e_.builder_.CreateCall(e_.rt_fn(what, e_.void_ty_, {e_.ptr_ty_}),
                               {e_.coro_header_});
    };
    tell_runtime("slang_rt_coro_cleanup_enter");
    if (before_cleanups)
        before_cleanups();
    CleanupEmitter(e_).emit_cleanups_for_jump(0);
    if (e_.is_terminated())
        return;
    if (e_.coro_has_begun_ && e_.traces_function(e_.cur_hir_fn_)) {
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_trace_exit", e_.void_ty_, {e_.ptr_ty_}),
            {e_.make_global_cstr(e_.cur_hir_fn_->name)});
    }
    tell_runtime("slang_rt_coro_cleanup_leave");
    tell_runtime("slang_rt_coro_leave_cancelled");
    e_.builder_.CreateBr(e_.coro_end_bb_);
}

void CoroutineFrame::finish()
{
    llvm::IRBuilder<>& b = e_.builder_;
    auto* token = llvm::Type::getTokenTy(e_.ctx_);

    // Who goes on: the caller, or whoever waits for the task.
    b.SetInsertPoint(e_.coro_end_bb_);
    llvm::Value* task = load_task();
    llvm::Value* caller = b.CreateLoad(e_.ptr_ty_, header_field(SLANG_FRAME_CALLER));
    llvm::Value* is_first = b.CreateIsNull(caller);
    b.CreateStore(b.CreateSelect(is_first, e_.coro_header_, caller),
                  b.CreateConstInBoundsGEP1_64(e_.i8_ty_, task, SLANG_TASK_FRAME));
    b.CreateStore(b.CreateSelect(is_first, b.getInt32(SLANG_STOP_ENDS),
                                 b.getInt32(SLANG_STOP_SWITCH_FRAME)),
                  b.CreateConstInBoundsGEP1_64(e_.i8_ty_, task, SLANG_TASK_STOP_REASON));
    emit_suspend(/*is_final=*/true, nullptr);

    auto* free_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.give_back", e_.cur_llvm_fn_);
    b.SetInsertPoint(e_.coro_free_bb_);
    llvm::Value* memory = b.CreateCall(
        e_.rt_fn("llvm.coro.free", e_.ptr_ty_, {token, e_.ptr_ty_}),
        {e_.coro_id_, e_.coro_handle_});
    b.CreateCondBr(b.CreateIsNull(memory), e_.coro_suspend_bb_, free_bb);
    b.SetInsertPoint(free_bb);
    llvm::Value* size = b.CreateCall(e_.rt_fn("llvm.coro.size.i64", e_.i64_ty_, {}), {});
    b.CreateCall(
        e_.rt_fn("slang_rt_coro_free", e_.void_ty_, {e_.ptr_ty_, e_.i64_ty_}),
        {memory, size});
    b.CreateBr(e_.coro_suspend_bb_);

    b.SetInsertPoint(e_.coro_suspend_bb_);
    b.CreateCall(
        e_.rt_fn("llvm.coro.end", e_.i1_ty_, {e_.ptr_ty_, e_.i1_ty_, token}),
        {e_.coro_handle_, b.getFalse(), llvm::ConstantTokenNone::get(e_.ctx_)});
    b.CreateRet(e_.coro_header_);

    keep_lent_temporaries(*e_.cur_llvm_fn_, *llvm::cast<llvm::Instruction>(e_.coro_handle_),
                          *e_.coro_end_bb_, *e_.coro_header_);
    e_.in_coro_ = false;
}

OtherFunctionScope::OtherFunctionScope(IrEmitter& emitter)
    : e_(emitter), saved_(std::exchange(static_cast<FnState&>(emitter), FnState{})),
      insert_point_(emitter.builder_)
{
    e_.builder_.SetCurrentDebugLocation(llvm::DebugLoc());
}

OtherFunctionScope::~OtherFunctionScope()
{
    static_cast<FnState&>(e_) = std::move(saved_);
}

} // namespace slang::codegen
