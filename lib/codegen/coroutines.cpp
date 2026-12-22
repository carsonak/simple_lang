/// @file
/// @brief Stackless LLVM coroutine lowering, tasks, suspending calls, and `select`.

#include "coroutines.hpp"
#include "calls.hpp"
#include "cleanup.hpp"
#include "coro_loops.hpp"
#include "ir_emitter_impl.hpp"
#include "relocation.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Attributes.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

namespace {

/// Byte size of `SlangTask` in `lib/runtime/rt_coro.cpp`.
constexpr std::uint64_t kPromiseBytes = 96;

} // namespace

llvm::Type* Coroutines::promise_storage_ty() const
{
    return llvm::ArrayType::get(e_.i8_ty_, kPromiseBytes);
}

llvm::GlobalVariable* Coroutines::fn_descriptor(const std::string& name,
                                                llvm::Constant* plain,
                                                llvm::Constant* coro,
                                                bool may_suspend)
{
    const std::string gname = "__slang_fndesc_" + name;
    if (auto* existing = e_.mod_.getNamedGlobal(gname))
        return existing;
    auto* desc_ty = llvm::StructType::get(e_.ctx_, {e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_});
    auto* null_p = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    auto* init = llvm::ConstantStruct::get(
        desc_ty, {plain != nullptr ? plain : null_p,
                  coro != nullptr && may_suspend ? coro : null_p,
                  coro != nullptr ? coro : null_p});
    return new llvm::GlobalVariable(e_.mod_, desc_ty, /*isConstant=*/true,
                                    llvm::GlobalValue::InternalLinkage, init,
                                    gname);
}

void Coroutines::emit_coro_dual_entry(const HirFunction& fn)
{
    llvm::Function* coro_fn = e_.coro_fn_map_.at(fn.name);
    coro_fn->addFnAttr(llvm::Attribute::PresplitCoroutine);

    e_.cur_hir_fn_ = &fn;
    e_.cur_llvm_fn_ = coro_fn;
    e_.in_coro_ = true;
    e_.coro_ret_slot_ = coro_fn->getArg(0);
    e_.local_slots_.assign(fn.locals.size(), nullptr);
    e_.local_types_.assign(fn.locals.size(), nullptr);
    e_.alias_slots_.assign(fn.locals.size(), nullptr);
    e_.local_flags_.assign(fn.locals.size(), nullptr);
    e_.local_region_depth_.assign(fn.locals.size(), 0);
    e_.control_stack_.clear();
    e_.cleanups_.clear();

    auto* entry = llvm::BasicBlock::Create(e_.ctx_, "entry", coro_fn);
    auto* alloc_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.alloc", coro_fn);
    auto* begin_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.begin", coro_fn);
    auto* start_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.start", coro_fn);
    auto* body_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.body", coro_fn);
    auto* pre_cancel_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.pre_cancel", coro_fn);
    e_.coro_final_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.final", coro_fn);
    e_.coro_free_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.free", coro_fn);
    auto* do_free_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.do_free", coro_fn);
    e_.coro_suspend_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.suspend", coro_fn);

    e_.builder_.SetInsertPoint(entry);

    // Debug info subprogram for `$coro` (lines & stack traces).
    e_.cur_di_sp_ = nullptr;
    if (e_.dib_ != nullptr && !fn.is_extern) {
        auto* sub_ty =
            e_.dib_->createSubroutineType(e_.dib_->getOrCreateTypeArray({}));
        const unsigned line = fn.span.start.line > 0 ? fn.span.start.line : 1;
        const unsigned col =
            fn.span.start.column > 0 ? fn.span.start.column : 1;
        llvm::DIFile* file = e_.di_files_.at(fn.span.start.file);
        e_.cur_di_sp_ = e_.dib_->createFunction(
            file, fn.name, coro_fn->getName(), file, line, sub_ty, line,
            llvm::DINode::FlagPrototyped,
            llvm::DISubprogram::SPFlagDefinition);
        coro_fn->setSubprogram(e_.cur_di_sp_);
        e_.builder_.SetCurrentDebugLocation(
            llvm::DILocation::get(e_.ctx_, line, col, e_.cur_di_sp_));
    }

    // 1. Entry allocas (promise, locals, active_region_slot).
    //    NOTE: No stores to frame allocas may precede `llvm.coro.begin`!
    e_.coro_promise_ =
        e_.builder_.CreateAlloca(promise_storage_ty(), nullptr, "coro.promise");
    e_.coro_promise_->setAlignment(llvm::Align(16));

    for (const auto& loc : fn.locals) {
        llvm::Type* lty = e_.lower_type(loc.type);
        if (lty->isVoidTy())
            lty = e_.i8_ty_;
        e_.local_types_[loc.id] = lty;
        e_.local_slots_[loc.id] =
            e_.builder_.CreateAlloca(lty, nullptr, loc.name);
    }
    e_.active_region_slot_ =
        e_.builder_.CreateAlloca(e_.ptr_ty_, nullptr, "__active_region");

    auto* token_ty = llvm::Type::getTokenTy(e_.ctx_);
    auto coro_id_fn = e_.rt_fn("llvm.coro.id", token_ty,
                               {e_.i32_ty_, e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_});
    auto coro_alloc_fn = e_.rt_fn("llvm.coro.alloc", e_.i1_ty_, {token_ty});
    auto coro_size_fn = e_.rt_fn("llvm.coro.size.i64", e_.i64_ty_, {});
    auto coro_begin_fn =
        e_.rt_fn("llvm.coro.begin", e_.ptr_ty_, {token_ty, e_.ptr_ty_});
    auto coro_suspend_fn =
        e_.rt_fn("llvm.coro.suspend", e_.i8_ty_, {token_ty, e_.i1_ty_});
    auto coro_free_fn =
        e_.rt_fn("llvm.coro.free", e_.ptr_ty_, {token_ty, e_.ptr_ty_});
    auto coro_end_fn =
        e_.rt_fn("llvm.coro.end", e_.i1_ty_, {e_.ptr_ty_, e_.i1_ty_, token_ty});

    auto* null_ptr = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    llvm::Value* id = e_.builder_.CreateCall(
        coro_id_fn,
        {llvm::ConstantInt::get(e_.i32_ty_, 16), e_.coro_promise_, null_ptr,
         null_ptr});
    llvm::Value* need_alloc = e_.builder_.CreateCall(coro_alloc_fn, {id});
    e_.builder_.CreateCondBr(need_alloc, alloc_bb, begin_bb);

    // 2. Dynamic frame allocation (elided if CoroElide turns need_alloc false).
    e_.builder_.SetInsertPoint(alloc_bb);
    llvm::Value* alloc_sz = e_.builder_.CreateCall(coro_size_fn, {});
    llvm::Value* raw_mem = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_alloc", e_.ptr_ty_, {e_.i64_ty_}), {alloc_sz});
    e_.builder_.CreateBr(begin_bb);

    // 3. `llvm.coro.begin` and promise/parameter initialization (strictly dominated by hdl).
    e_.builder_.SetInsertPoint(begin_bb);
    auto* mem_phi = e_.builder_.CreatePHI(e_.ptr_ty_, 2, "coro.mem");
    mem_phi->addIncoming(null_ptr, entry);
    mem_phi->addIncoming(raw_mem, alloc_bb);
    llvm::Value* hdl = e_.builder_.CreateCall(coro_begin_fn, {id, mem_phi});
    llvm::Value* sz_val = e_.builder_.CreateCall(coro_size_fn, {});
    llvm::Value* sz32 = e_.builder_.CreateTrunc(sz_val, e_.i32_ty_);
    auto* init_call = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_init_frame", e_.void_ty_,
                 {e_.ptr_ty_, e_.ptr_ty_, e_.i32_ty_, e_.ptr_ty_}),
        {e_.coro_promise_, hdl, sz32, e_.make_global_cstr(fn.name)});
    e_.coro_init_anchor_ = init_call;

    // Keep all coroutine local slots alive across suspend points so borrowed
    // pointers (`x.&`) passed to suspending callees stay in the coroutine frame.
    auto lt_start_fn = e_.rt_fn("llvm.lifetime.start.p0", e_.void_ty_,
                                {e_.i64_ty_, e_.ptr_ty_});
    const auto& dl = e_.mod_.getDataLayout();
    for (const auto& loc : fn.locals) {
        if (e_.lower_type(loc.type)->isVoidTy())
            continue;
        const std::uint64_t sz =
            dl.getTypeAllocSize(e_.local_types_[loc.id]).getFixedValue();
        e_.builder_.CreateCall(
            lt_start_fn,
            {llvm::ConstantInt::get(e_.i64_ty_, sz), e_.local_slots_[loc.id]});
    }

    const bool hidden_region = fn.allocates && fn.name != "main";
    if (hidden_region) {
        e_.builder_.CreateStore(
            coro_fn->getArg(static_cast<unsigned>(1 + fn.params.size())),
            e_.active_region_slot_);
    } else {
        e_.builder_.CreateStore(null_ptr, e_.active_region_slot_);
    }

    for (std::size_t i = 0; i < fn.params.size(); ++i) {
        const LocalId pid = fn.params[i];
        e_.builder_.CreateStore(coro_fn->getArg(static_cast<unsigned>(1 + i)),
                                e_.local_slots_[pid]);
        CleanupEmitter(e_).own_local(pid);
    }
    if (fn.is_closure_lifted && !fn.capture_unpack_locals.empty())
        e_.emit_capture_unpack(fn);

    // 4. Initial suspend so ramp returns `SlangTask*` (%promise) immediately.
    llvm::Value* init_susp = e_.builder_.CreateCall(
        coro_suspend_fn, {llvm::ConstantTokenNone::get(e_.ctx_),
                          llvm::ConstantInt::getFalse(e_.ctx_)});
    auto* init_sw = e_.builder_.CreateSwitch(init_susp, e_.coro_suspend_bb_, 2);
    init_sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 0), start_bb);
    init_sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 1), e_.coro_free_bb_);

    // 5. On first resume, check if cancelled before running user code.
    e_.builder_.SetInsertPoint(start_bb);
    llvm::Value* pre_c = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_is_cancelled", e_.i32_ty_, {e_.ptr_ty_}),
        {e_.coro_promise_});
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpNE(pre_c, llvm::ConstantInt::get(e_.i32_ty_, 0)),
        pre_cancel_bb, body_bb);

    e_.builder_.SetInsertPoint(pre_cancel_bb);
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_drop_enter", e_.void_ty_, {e_.ptr_ty_}),
        {e_.coro_promise_});
    CleanupEmitter(e_).emit_cleanups_for_jump(0);
    if (!e_.is_terminated()) {
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_drop_exit", e_.void_ty_, {e_.ptr_ty_}),
            {e_.coro_promise_});
        e_.builder_.CreateBr(e_.coro_final_bb_);
    }

    // 6. Emit function body.
    e_.builder_.SetInsertPoint(body_bb);
    if (e_.opts_.instrument_functions && !fn.is_no_profile && !fn.is_extern) {
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_trace_enter", e_.void_ty_, {e_.ptr_ty_}),
            {e_.make_global_cstr(fn.name)});
    }
    if (fn.body != nullptr)
        e_.emit_block(*fn.body);

    // Fallthrough return (void or default zero value).
    if (!e_.is_terminated()) {
        llvm::Type* rty = e_.lower_type(fn.ret_type);
        llvm::Value* def_val =
            rty->isVoidTy() ? nullptr : llvm::Constant::getNullValue(rty);
        e_.emit_return(def_val);
    }

    // 7. Final suspend (`final = true` marks hdl.done() == true).
    e_.builder_.SetInsertPoint(e_.coro_final_bb_);
    auto lt_end_fn = e_.rt_fn("llvm.lifetime.end.p0", e_.void_ty_,
                              {e_.i64_ty_, e_.ptr_ty_});
    for (const auto& loc : fn.locals) {
        if (e_.lower_type(loc.type)->isVoidTy())
            continue;
        const std::uint64_t sz =
            dl.getTypeAllocSize(e_.local_types_[loc.id]).getFixedValue();
        e_.builder_.CreateCall(
            lt_end_fn,
            {llvm::ConstantInt::get(e_.i64_ty_, sz), e_.local_slots_[loc.id]});
    }
    llvm::Value* fin_susp = e_.builder_.CreateCall(
        coro_suspend_fn, {llvm::ConstantTokenNone::get(e_.ctx_),
                          llvm::ConstantInt::getTrue(e_.ctx_)});
    auto* fin_sw = e_.builder_.CreateSwitch(fin_susp, e_.coro_suspend_bb_, 1);
    fin_sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 1), e_.coro_free_bb_);

    // 8. Cleanup / free frame block.
    e_.builder_.SetInsertPoint(e_.coro_free_bb_);
    llvm::Value* fmem = e_.builder_.CreateCall(coro_free_fn, {id, hdl});
    llvm::Value* has_mem = e_.builder_.CreateICmpNE(fmem, null_ptr);
    e_.builder_.CreateCondBr(has_mem, do_free_bb, e_.coro_suspend_bb_);

    e_.builder_.SetInsertPoint(do_free_bb);
    llvm::Value* fsz = e_.builder_.CreateCall(coro_size_fn, {});
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_free", e_.void_ty_, {e_.ptr_ty_, e_.i64_ty_}),
        {fmem, fsz});
    e_.builder_.CreateBr(e_.coro_suspend_bb_);

    // 9. Suspend epilogue returning `%promise`.
    e_.builder_.SetInsertPoint(e_.coro_suspend_bb_);
    e_.builder_.CreateCall(coro_end_fn,
                           {hdl, llvm::ConstantInt::getFalse(e_.ctx_),
                            llvm::ConstantTokenNone::get(e_.ctx_)});
    e_.builder_.CreateRet(e_.coro_promise_);

    e_.in_coro_ = false;
    e_.coro_promise_ = nullptr;
    e_.coro_ret_slot_ = nullptr;
    e_.coro_final_bb_ = nullptr;
    e_.coro_free_bb_ = nullptr;
    e_.coro_suspend_bb_ = nullptr;
    e_.coro_init_anchor_ = nullptr;
    e_.cur_di_sp_ = nullptr;
    e_.builder_.SetCurrentDebugLocation(llvm::DebugLoc());
}

void Coroutines::emit_suspend_point(bool check_cancel)
{
    auto* token_ty = llvm::Type::getTokenTy(e_.ctx_);
    auto coro_suspend_fn =
        e_.rt_fn("llvm.coro.suspend", e_.i8_ty_, {token_ty, e_.i1_ty_});
    auto* resume_bb =
        llvm::BasicBlock::Create(e_.ctx_, "coro.resume", e_.cur_llvm_fn_);
    llvm::Value* susp = e_.builder_.CreateCall(
        coro_suspend_fn, {llvm::ConstantTokenNone::get(e_.ctx_),
                          llvm::ConstantInt::getFalse(e_.ctx_)});
    auto* sw = e_.builder_.CreateSwitch(susp, e_.coro_suspend_bb_, 2);
    sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 0), resume_bb);
    sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 1), e_.coro_free_bb_);

    e_.builder_.SetInsertPoint(resume_bb);
    if (check_cancel)
        emit_cancel_check();
}

void Coroutines::emit_cancel_check()
{
    if (!e_.in_coro_)
        return;
    llvm::Value* c = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_is_cancelled", e_.i32_ty_, {e_.ptr_ty_}),
        {e_.coro_promise_});
    auto* cancel_bb =
        llvm::BasicBlock::Create(e_.ctx_, "coro.cancel", e_.cur_llvm_fn_);
    auto* cont_bb =
        llvm::BasicBlock::Create(e_.ctx_, "coro.cont", e_.cur_llvm_fn_);
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpNE(c, llvm::ConstantInt::get(e_.i32_ty_, 0)),
        cancel_bb, cont_bb);

    e_.builder_.SetInsertPoint(cancel_bb);
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_drop_enter", e_.void_ty_, {e_.ptr_ty_}),
        {e_.coro_promise_});
    CleanupEmitter(e_).emit_cleanups_for_jump(0);
    if (!e_.is_terminated()) {
        if (e_.opts_.instrument_functions && e_.cur_hir_fn_ != nullptr &&
            !e_.cur_hir_fn_->is_no_profile && !e_.cur_hir_fn_->is_extern) {
            e_.builder_.CreateCall(
                e_.rt_fn("slang_rt_trace_exit", e_.void_ty_, {e_.ptr_ty_}),
                {e_.make_global_cstr(e_.cur_hir_fn_->name)});
        }
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_drop_exit", e_.void_ty_, {e_.ptr_ty_}),
            {e_.coro_promise_});
        e_.builder_.CreateBr(e_.coro_final_bb_);
    }

    e_.builder_.SetInsertPoint(cont_bb);
}

llvm::Value* Coroutines::await_child_frame(llvm::Value* child,
                                           llvm::AllocaInst* ret_slot,
                                           llvm::Type* llvm_ret_ty)
{
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_prep_call", e_.void_ty_,
                 {e_.ptr_ty_, e_.ptr_ty_}),
        {e_.coro_promise_, child});
    emit_suspend_point(/*check_cancel=*/false);

    // Destroy finished child frame directly via `llvm.coro.destroy` (also enables CoroElide).
    llvm::Value* child_hdl = e_.builder_.CreateLoad(e_.ptr_ty_, child);
    e_.builder_.CreateCall(
        e_.rt_fn("llvm.coro.destroy", e_.void_ty_, {e_.ptr_ty_}), {child_hdl});

    // Propagate cooperative cancellation before reading `%ret_slot`.
    emit_cancel_check();

    if (ret_slot == nullptr || llvm_ret_ty->isVoidTy())
        return nullptr;
    return e_.builder_.CreateLoad(llvm_ret_ty, ret_slot);
}

llvm::Value* Coroutines::emit_coro_call(const std::string& callee_name,
                                        const std::vector<llvm::Value*>& args,
                                        TypeId ret_ty)
{
    llvm::Function* coro_callee = e_.coro_fn_map_.at(callee_name);
    llvm::Type* rty = e_.lower_type(ret_ty);
    llvm::AllocaInst* ret_slot =
        !rty->isVoidTy() ? e_.create_entry_alloca(rty, "coro.call.res") : nullptr;
    llvm::Value* slot_arg =
        ret_slot != nullptr
            ? static_cast<llvm::Value*>(ret_slot)
            : llvm::ConstantPointerNull::get(e_.ptr_ty_);

    std::vector<llvm::Value*> full_args;
    full_args.reserve(args.size() + 1);
    full_args.push_back(slot_arg);
    full_args.insert(full_args.end(), args.begin(), args.end());

    llvm::Value* child = e_.builder_.CreateCall(coro_callee, full_args);
    return await_child_frame(child, ret_slot, rty);
}

llvm::Value* Coroutines::emit_descriptor_call(llvm::Value* desc_ptr,
                                              const std::vector<llvm::Value*>& args,
                                              TypeId ret_ty, bool starts_task)
{
    auto* desc_ty =
        llvm::StructType::get(e_.ctx_, {e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_});
    llvm::Value* plain_fn = e_.builder_.CreateLoad(
        e_.ptr_ty_, e_.builder_.CreateStructGEP(desc_ty, desc_ptr, 0));
    llvm::Value* coro_fn = e_.builder_.CreateLoad(
        e_.ptr_ty_, e_.builder_.CreateStructGEP(desc_ty, desc_ptr,
                                                  starts_task ? 2 : 1));

    llvm::Type* rty = e_.lower_type(ret_ty);
    std::vector<llvm::Type*> plain_params;
    plain_params.reserve(args.size());
    for (llvm::Value* a : args)
        plain_params.push_back(a->getType());
    auto* plain_ft = llvm::FunctionType::get(rty, plain_params, false);

    if (!e_.in_coro_) {
        return e_.builder_.CreateCall(plain_ft, plain_fn, args);
    }

    llvm::AllocaInst* res_slot =
        !rty->isVoidTy() ? e_.create_entry_alloca(rty, "dyn.call.res") : nullptr;
    auto* is_coro_bb =
        llvm::BasicBlock::Create(e_.ctx_, "dyn.coro", e_.cur_llvm_fn_);
    auto* is_plain_bb =
        llvm::BasicBlock::Create(e_.ctx_, "dyn.plain", e_.cur_llvm_fn_);
    auto* merge_bb =
        llvm::BasicBlock::Create(e_.ctx_, "dyn.done", e_.cur_llvm_fn_);

    llvm::Value* has_coro = e_.builder_.CreateICmpNE(
        coro_fn, llvm::ConstantPointerNull::get(e_.ptr_ty_));
    e_.builder_.CreateCondBr(has_coro, is_coro_bb, is_plain_bb);

    // Direct call when callee never suspends (zero coroutine overhead!).
    e_.builder_.SetInsertPoint(is_plain_bb);
    llvm::Value* plain_res = e_.builder_.CreateCall(plain_ft, plain_fn, args);
    if (res_slot != nullptr)
        e_.builder_.CreateStore(plain_res, res_slot);
    e_.builder_.CreateBr(merge_bb);

    // Suspending coroutine call when callee may suspend.
    e_.builder_.SetInsertPoint(is_coro_bb);
    llvm::Value* slot_arg =
        res_slot != nullptr
            ? static_cast<llvm::Value*>(res_slot)
            : llvm::ConstantPointerNull::get(e_.ptr_ty_);
    std::vector<llvm::Type*> coro_params;
    coro_params.reserve(args.size() + 1);
    coro_params.push_back(e_.ptr_ty_);
    coro_params.insert(coro_params.end(), plain_params.begin(), plain_params.end());
    std::vector<llvm::Value*> coro_args;
    coro_args.reserve(args.size() + 1);
    coro_args.push_back(slot_arg);
    coro_args.insert(coro_args.end(), args.begin(), args.end());

    auto* coro_ft = llvm::FunctionType::get(e_.ptr_ty_, coro_params, false);
    llvm::Value* child = e_.builder_.CreateCall(coro_ft, coro_fn, coro_args);
    (void)await_child_frame(child, nullptr, e_.void_ty_);
    e_.builder_.CreateBr(merge_bb);

    e_.builder_.SetInsertPoint(merge_bb);
    return res_slot != nullptr ? e_.builder_.CreateLoad(rty, res_slot) : nullptr;
}

llvm::Value* Coroutines::emit_indirect_dispatch(llvm::Value* fn_val,
                                                const std::vector<llvm::Value*>& args,
                                                TypeId ret_ty, bool starts_task)
{
    llvm::Value* desc_ptr = e_.builder_.CreateExtractValue(fn_val, 0);
    std::vector<llvm::Value*> full_args{e_.builder_.CreateExtractValue(fn_val, 1)};
    full_args.insert(full_args.end(), args.begin(), args.end());
    return emit_descriptor_call(desc_ptr, full_args, ret_ty, starts_task);
}

llvm::Value* Coroutines::emit_coro_spawn(const HirCall& call, TypeId ret)
{
    const bool is_indirect = call.callee_expr != nullptr;
    const bool is_interface = call.callee_name == kInterfaceCall;
    const HirFunction* meta =
        (!is_indirect && !is_interface && e_.fn_meta_.contains(call.callee_name))
            ? e_.fn_meta_.at(call.callee_name)
            : nullptr;
    const bool takes_region =
        is_indirect || is_interface ||
        (meta != nullptr && meta->allocates && meta->name != "main");

    // Evaluate operands in exact source order.
    std::vector<llvm::Value*> arg_vals;
    llvm::Value* callee = nullptr;
    const auto emit_callee = [&] {
        callee = CleanupEmitter(e_).emit_clone(
            e_.emit_borrow(call.callee_expr.get()), call.callee_expr->type);
    };
    const bool in_place = is_indirect && is_borrowed_value(*call.callee_expr);
    if (is_indirect && !in_place)
        emit_callee();
    arg_vals = e_.emit_operands(call.args, call.order);
    if (in_place)
        emit_callee();
    if (takes_region)
        arg_vals.push_back(CallEmitter(e_).emit_region_argument(call));

    auto* null_ptr = llvm::ConstantPointerNull::get(e_.ptr_ty_);

    // A function that can stop, on its own account or inside a loop, starts as its
    // coroutine copy, in a single allocation.
    if (meta != nullptr && e_.has_coro_copy(*meta)) {
        std::vector<llvm::Value*> coro_args;
        coro_args.reserve(arg_vals.size() + 1);
        coro_args.push_back(null_ptr); // %ret_slot = null (root task writes result_word)
        coro_args.insert(coro_args.end(), arg_vals.begin(), arg_vals.end());
        llvm::Value* frame =
            e_.builder_.CreateCall(e_.coro_fn_map_.at(call.callee_name), coro_args);
        if (llvm::Function* dtor = e_.word_dtor(ret)) {
            e_.builder_.CreateCall(
                e_.rt_fn("slang_rt_task_set_result_dtor", e_.void_ty_,
                         {e_.ptr_ty_, e_.ptr_ty_}),
                {frame, dtor});
        }
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_spawn_frame", e_.ptr_ty_, {e_.ptr_ty_}),
            {frame});
    }

    // General path (direct call of a plain function without loops, indirect function value, or interface call):
    // synthesize a lightweight single-allocation `$coro` wrapper so every `Task![T]`
    // shares the exact same 96-byte `SlangTask` frame layout and work-stealing scheduler.
    std::vector<llvm::Type*> wrap_params;
    wrap_params.push_back(e_.ptr_ty_); // unused %ret_slot
    for (llvm::Value* v : arg_vals)
        wrap_params.push_back(v->getType());
    if (is_indirect)
        wrap_params.push_back(e_.closure_ty_);

    const std::string wrap_name = support::format(
        "__coro_wrap_{}_{}$coro",
        is_indirect ? "fn" : (is_interface ? "iface" : call.callee_name),
        e_.thunk_counter_++);
    auto* wrap_ft = llvm::FunctionType::get(e_.ptr_ty_, wrap_params, false);
    auto* wrap_fn = llvm::Function::Create(
        wrap_ft, llvm::Function::InternalLinkage, wrap_name, e_.mod_);
    wrap_fn->addFnAttr(llvm::Attribute::PresplitCoroutine);

    {
        const auto saved_ip = e_.builder_.saveIP();
        const auto saved_loc = e_.builder_.getCurrentDebugLocation();
        llvm::Function* const saved_llvm_fn = e_.cur_llvm_fn_;
        const HirFunction* const saved_hir_fn = e_.cur_hir_fn_;
        const bool saved_in_coro = e_.in_coro_;
        llvm::AllocaInst* const saved_promise = e_.coro_promise_;
        llvm::Value* const saved_ret_slot = e_.coro_ret_slot_;
        llvm::BasicBlock* const saved_final = e_.coro_final_bb_;
        llvm::BasicBlock* const saved_free = e_.coro_free_bb_;
        llvm::BasicBlock* const saved_susp = e_.coro_suspend_bb_;
        llvm::Instruction* const saved_anchor = e_.coro_init_anchor_;
        auto saved_cleanups = std::move(e_.cleanups_);

        e_.cur_llvm_fn_ = wrap_fn;
        e_.cur_hir_fn_ = nullptr;
        e_.in_coro_ = true;
        e_.coro_ret_slot_ = wrap_fn->getArg(0);
        e_.cleanups_.clear();
        e_.builder_.SetCurrentDebugLocation(llvm::DebugLoc());

        auto* entry = llvm::BasicBlock::Create(e_.ctx_, "entry", wrap_fn);
        auto* alloc_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.alloc", wrap_fn);
        auto* begin_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.begin", wrap_fn);
        auto* start_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.start", wrap_fn);
        auto* body_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.body", wrap_fn);
        auto* cancel_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.cancel", wrap_fn);
        e_.coro_final_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.final", wrap_fn);
        e_.coro_free_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.free", wrap_fn);
        auto* do_free_bb = llvm::BasicBlock::Create(e_.ctx_, "coro.do_free", wrap_fn);
        e_.coro_suspend_bb_ = llvm::BasicBlock::Create(e_.ctx_, "coro.suspend", wrap_fn);

        e_.builder_.SetInsertPoint(entry);
        e_.coro_promise_ =
            e_.builder_.CreateAlloca(promise_storage_ty(), nullptr, "coro.promise");
        e_.coro_promise_->setAlignment(llvm::Align(16));

        std::vector<llvm::AllocaInst*> arg_slots;
        arg_slots.reserve(wrap_params.size() - 1);
        for (std::size_t i = 1; i < wrap_params.size(); ++i)
            arg_slots.push_back(e_.builder_.CreateAlloca(wrap_params[i], nullptr, "arg"));

        auto* token_ty = llvm::Type::getTokenTy(e_.ctx_);
        auto coro_id_fn = e_.rt_fn("llvm.coro.id", token_ty,
                                   {e_.i32_ty_, e_.ptr_ty_, e_.ptr_ty_, e_.ptr_ty_});
        auto coro_alloc_fn = e_.rt_fn("llvm.coro.alloc", e_.i1_ty_, {token_ty});
        auto coro_size_fn = e_.rt_fn("llvm.coro.size.i64", e_.i64_ty_, {});
        auto coro_begin_fn =
            e_.rt_fn("llvm.coro.begin", e_.ptr_ty_, {token_ty, e_.ptr_ty_});
        auto coro_suspend_fn =
            e_.rt_fn("llvm.coro.suspend", e_.i8_ty_, {token_ty, e_.i1_ty_});
        auto coro_free_fn =
            e_.rt_fn("llvm.coro.free", e_.ptr_ty_, {token_ty, e_.ptr_ty_});
        auto coro_end_fn =
            e_.rt_fn("llvm.coro.end", e_.i1_ty_, {e_.ptr_ty_, e_.i1_ty_, token_ty});

        llvm::Value* id = e_.builder_.CreateCall(
            coro_id_fn, {llvm::ConstantInt::get(e_.i32_ty_, 16),
                         e_.coro_promise_, null_ptr, null_ptr});
        llvm::Value* need_alloc = e_.builder_.CreateCall(coro_alloc_fn, {id});
        e_.builder_.CreateCondBr(need_alloc, alloc_bb, begin_bb);

        e_.builder_.SetInsertPoint(alloc_bb);
        llvm::Value* alloc_sz = e_.builder_.CreateCall(coro_size_fn, {});
        llvm::Value* raw_mem = e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_alloc", e_.ptr_ty_, {e_.i64_ty_}),
            {alloc_sz});
        e_.builder_.CreateBr(begin_bb);

        e_.builder_.SetInsertPoint(begin_bb);
        auto* mem_phi = e_.builder_.CreatePHI(e_.ptr_ty_, 2, "coro.mem");
        mem_phi->addIncoming(null_ptr, entry);
        mem_phi->addIncoming(raw_mem, alloc_bb);
        llvm::Value* hdl = e_.builder_.CreateCall(coro_begin_fn, {id, mem_phi});
        llvm::Value* sz32 = e_.builder_.CreateTrunc(
            e_.builder_.CreateCall(coro_size_fn, {}), e_.i32_ty_);
        auto* init_call = e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_init_frame", e_.void_ty_,
                     {e_.ptr_ty_, e_.ptr_ty_, e_.i32_ty_, e_.ptr_ty_}),
            {e_.coro_promise_, hdl, sz32,
             e_.make_global_cstr(meta != nullptr ? meta->name : wrap_name)});
        e_.coro_init_anchor_ = init_call;

        for (std::size_t i = 0; i < arg_slots.size(); ++i) {
            e_.builder_.CreateStore(
                wrap_fn->getArg(static_cast<unsigned>(1 + i)), arg_slots[i]);
        }

        llvm::Value* init_susp = e_.builder_.CreateCall(
            coro_suspend_fn, {llvm::ConstantTokenNone::get(e_.ctx_),
                              llvm::ConstantInt::getFalse(e_.ctx_)});
        auto* init_sw = e_.builder_.CreateSwitch(init_susp, e_.coro_suspend_bb_, 2);
        init_sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 0), start_bb);
        init_sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 1), e_.coro_free_bb_);

        // If cancelled before starting, drop owned arguments cleanly.
        e_.builder_.SetInsertPoint(start_bb);
        llvm::Value* pre_c = e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_is_cancelled", e_.i32_ty_, {e_.ptr_ty_}),
            {e_.coro_promise_});
        e_.builder_.CreateCondBr(
            e_.builder_.CreateICmpNE(pre_c, llvm::ConstantInt::get(e_.i32_ty_, 0)),
            cancel_bb, body_bb);

        e_.builder_.SetInsertPoint(cancel_bb);
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_drop_enter", e_.void_ty_, {e_.ptr_ty_}),
            {e_.coro_promise_});
        for (std::size_t i = 0; i < call.args.size(); ++i) {
            if (type_needs_drop(e_.hir_, call.args[i]->type)) {
                CleanupEmitter(e_).emit_drop_at(arg_slots[i], call.args[i]->type,
                                                null_ptr);
            }
        }
        if (is_indirect) {
            CleanupEmitter(e_).emit_drop_at(arg_slots.back(),
                                            call.callee_expr->type, null_ptr);
        }
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_drop_exit", e_.void_ty_, {e_.ptr_ty_}),
            {e_.coro_promise_});
        e_.builder_.CreateBr(e_.coro_final_bb_);

        // Normal execution of plain / indirect / interface callee.
        e_.builder_.SetInsertPoint(body_bb);
        std::vector<llvm::Value*> call_args;
        call_args.reserve(arg_vals.size());
        for (std::size_t i = 0; i < arg_vals.size(); ++i)
            call_args.push_back(e_.builder_.CreateLoad(wrap_params[1 + i], arg_slots[i]));

        llvm::Value* ret_v = nullptr;
        if (is_indirect) {
            llvm::Value* fn_v =
                e_.builder_.CreateLoad(e_.closure_ty_, arg_slots.back());
            ret_v = emit_indirect_dispatch(fn_v, call_args, ret,
                                           /*starts_task=*/true);
            CleanupEmitter(e_).emit_handle_call("slang_rt_shared_drop", fn_v,
                                                call.callee_expr->type);
        } else if (is_interface) {
            ret_v = e_.emit_interface_call(call, std::move(call_args),
                                           /*starts_task=*/true);
        } else {
            ret_v = e_.builder_.CreateCall(e_.fn_map_.at(call.callee_name), call_args);
        }
        if (!e_.is_terminated()) {
            llvm::Value* word = e_.encode_word(ret_v, ret);
            e_.builder_.CreateCall(
                e_.rt_fn("slang_rt_coro_mark_result", e_.void_ty_,
                         {e_.ptr_ty_, e_.i64_ty_, e_.i32_ty_}),
                {e_.coro_promise_, word, llvm::ConstantInt::get(e_.i32_ty_, 1)});
            e_.builder_.CreateBr(e_.coro_final_bb_);
        }

        e_.builder_.SetInsertPoint(e_.coro_final_bb_);
        llvm::Value* fin_susp = e_.builder_.CreateCall(
            coro_suspend_fn, {llvm::ConstantTokenNone::get(e_.ctx_),
                              llvm::ConstantInt::getTrue(e_.ctx_)});
        auto* fin_sw = e_.builder_.CreateSwitch(fin_susp, e_.coro_suspend_bb_, 1);
        fin_sw->addCase(llvm::ConstantInt::get(e_.i8_ty_, 1), e_.coro_free_bb_);

        e_.builder_.SetInsertPoint(e_.coro_free_bb_);
        llvm::Value* fmem = e_.builder_.CreateCall(coro_free_fn, {id, hdl});
        e_.builder_.CreateCondBr(e_.builder_.CreateICmpNE(fmem, null_ptr),
                                 do_free_bb, e_.coro_suspend_bb_);
        e_.builder_.SetInsertPoint(do_free_bb);
        llvm::Value* fsz = e_.builder_.CreateCall(coro_size_fn, {});
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_free", e_.void_ty_,
                     {e_.ptr_ty_, e_.i64_ty_}),
            {fmem, fsz});
        e_.builder_.CreateBr(e_.coro_suspend_bb_);

        e_.builder_.SetInsertPoint(e_.coro_suspend_bb_);
        e_.builder_.CreateCall(coro_end_fn,
                               {hdl, llvm::ConstantInt::getFalse(e_.ctx_),
                                llvm::ConstantTokenNone::get(e_.ctx_)});
        e_.builder_.CreateRet(e_.coro_promise_);

        e_.cleanups_ = std::move(saved_cleanups);
        e_.cur_llvm_fn_ = saved_llvm_fn;
        e_.cur_hir_fn_ = saved_hir_fn;
        e_.in_coro_ = saved_in_coro;
        e_.coro_promise_ = saved_promise;
        e_.coro_ret_slot_ = saved_ret_slot;
        e_.coro_final_bb_ = saved_final;
        e_.coro_free_bb_ = saved_free;
        e_.coro_suspend_bb_ = saved_susp;
        e_.coro_init_anchor_ = saved_anchor;
        e_.builder_.restoreIP(saved_ip);
        e_.builder_.SetCurrentDebugLocation(saved_loc);
    }

    std::vector<llvm::Value*> wrap_args;
    wrap_args.push_back(null_ptr);
    wrap_args.insert(wrap_args.end(), arg_vals.begin(), arg_vals.end());
    if (is_indirect)
        wrap_args.push_back(callee);
    llvm::Value* frame = e_.builder_.CreateCall(wrap_fn, wrap_args);
    if (llvm::Function* dtor = e_.word_dtor(ret)) {
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_task_set_result_dtor", e_.void_ty_,
                     {e_.ptr_ty_, e_.ptr_ty_}),
            {frame, dtor});
    }
    return e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_spawn_frame", e_.ptr_ty_, {e_.ptr_ty_}),
        {frame});
}

llvm::Value* Coroutines::emit_task_wait(llvm::Value* task, TypeId id)
{
    llvm::Function* dtor = e_.word_dtor(id);
    if (!e_.in_coro_) {
        const char* fn = dtor != nullptr ? "slang_rt_task_take"
                                         : "slang_rt_task_wait";
        llvm::Value* word =
            e_.builder_.CreateCall(e_.rt_fn(fn, e_.i64_ty_, {e_.ptr_ty_}), {task});
        e_.emit_require_word(word, id, "waited on a task that was cancelled");
        return e_.decode_word(word, id);
    }

    llvm::Value* ready = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_prep_wait", e_.i32_ty_,
                 {e_.ptr_ty_, e_.ptr_ty_}),
        {e_.coro_promise_, task});
    auto* susp_bb =
        llvm::BasicBlock::Create(e_.ctx_, "wait.susp", e_.cur_llvm_fn_);
    auto* done_bb =
        llvm::BasicBlock::Create(e_.ctx_, "wait.done", e_.cur_llvm_fn_);
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpNE(ready, llvm::ConstantInt::get(e_.i32_ty_, 0)),
        done_bb, susp_bb);

    e_.builder_.SetInsertPoint(susp_bb);
    emit_suspend_point(/*check_cancel=*/false);
    e_.builder_.CreateBr(done_bb);

    e_.builder_.SetInsertPoint(done_bb);
    llvm::AllocaInst* has_res_slot = e_.create_entry_alloca(e_.i32_ty_, "wait.has");
    llvm::Value* word = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_finish_wait", e_.i64_ty_,
                 {e_.ptr_ty_, e_.i32_ty_, e_.ptr_ty_}),
        {task, llvm::ConstantInt::get(e_.i32_ty_, dtor != nullptr ? 1 : 0),
         has_res_slot});
    llvm::Value* has_res = e_.builder_.CreateLoad(e_.i32_ty_, has_res_slot);

    // If caller itself was cancelled while waiting, drop any owned result word and unwind.
    llvm::Value* cancelled = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_is_cancelled", e_.i32_ty_, {e_.ptr_ty_}),
        {e_.coro_promise_});
    auto* c_bb =
        llvm::BasicBlock::Create(e_.ctx_, "wait.cancel", e_.cur_llvm_fn_);
    auto* ok_bb =
        llvm::BasicBlock::Create(e_.ctx_, "wait.ok", e_.cur_llvm_fn_);
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpNE(cancelled, llvm::ConstantInt::get(e_.i32_ty_, 0)),
        c_bb, ok_bb);

    e_.builder_.SetInsertPoint(c_bb);
    if (dtor != nullptr) {
        auto* drop_w =
            llvm::BasicBlock::Create(e_.ctx_, "wait.drop_w", e_.cur_llvm_fn_);
        auto* after_w =
            llvm::BasicBlock::Create(e_.ctx_, "wait.after_w", e_.cur_llvm_fn_);
        e_.builder_.CreateCondBr(
            e_.builder_.CreateICmpNE(has_res, llvm::ConstantInt::get(e_.i32_ty_, 0)),
            drop_w, after_w);
        e_.builder_.SetInsertPoint(drop_w);
        e_.builder_.CreateCall(dtor, {word});
        e_.builder_.CreateBr(after_w);
        e_.builder_.SetInsertPoint(after_w);
    }
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_drop_enter", e_.void_ty_, {e_.ptr_ty_}),
        {e_.coro_promise_});
    CleanupEmitter(e_).emit_cleanups_for_jump(0);
    if (!e_.is_terminated()) {
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_coro_drop_exit", e_.void_ty_, {e_.ptr_ty_}),
            {e_.coro_promise_});
        e_.builder_.CreateBr(e_.coro_final_bb_);
    }

    e_.builder_.SetInsertPoint(ok_bb);
    // Trap RT0009 if the awaited task produced no result (even for non-drop types like i64).
    e_.emit_trap_if(
        e_.builder_.CreateICmpEQ(has_res, llvm::ConstantInt::get(e_.i32_ty_, 0)),
        diag::Code::RT0009, "waited on a task that was cancelled");
    return e_.decode_word(word, id);
}

void Coroutines::emit_task_cancel(llvm::Value* task)
{
    if (!e_.in_coro_) {
        e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_task_cancel", e_.void_ty_, {e_.ptr_ty_}),
            {task});
        return;
    }
    llvm::Value* ready = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_prep_cancel", e_.i32_ty_,
                 {e_.ptr_ty_, e_.ptr_ty_}),
        {e_.coro_promise_, task});
    auto* susp_bb =
        llvm::BasicBlock::Create(e_.ctx_, "cancel.susp", e_.cur_llvm_fn_);
    auto* done_bb =
        llvm::BasicBlock::Create(e_.ctx_, "cancel.done", e_.cur_llvm_fn_);
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpNE(ready, llvm::ConstantInt::get(e_.i32_ty_, 0)),
        done_bb, susp_bb);

    e_.builder_.SetInsertPoint(susp_bb);
    emit_suspend_point(/*check_cancel=*/false);
    e_.builder_.CreateBr(done_bb);

    e_.builder_.SetInsertPoint(done_bb);
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_finish_cancel", e_.void_ty_, {e_.ptr_ty_}),
        {task});
}

void Coroutines::emit_coro_yield()
{
    if (!e_.in_coro_) {
        e_.builder_.CreateCall(e_.rt_fn("slang_rt_coro_yield", e_.void_ty_, {}),
                               {});
        return;
    }
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_prep_yield", e_.void_ty_, {e_.ptr_ty_}),
        {e_.coro_promise_});
    emit_suspend_point(/*check_cancel=*/true);
}

Coroutines::LoopCheck Coroutines::begin_loop_check()
{
    const LoopCheck check{
        .yield = llvm::BasicBlock::Create(e_.ctx_, "for.yield", e_.cur_llvm_fn_),
        .turn = llvm::BasicBlock::Create(e_.ctx_, "for.turn", e_.cur_llvm_fn_),
    };
    llvm::Value* stop = e_.builder_.CreateCall(
        e_.rt_fn(kShouldYieldFn, e_.i32_ty_, {e_.ptr_ty_}), {e_.coro_promise_});
    e_.builder_.CreateCondBr(
        e_.builder_.CreateICmpNE(stop, llvm::ConstantInt::get(e_.i32_ty_, 0)),
        check.yield, check.turn);
    e_.builder_.SetInsertPoint(check.turn);
    return check;
}

void Coroutines::finish_loop_check(const LoopCheck& check)
{
    const llvm::IRBuilderBase::InsertPointGuard back(e_.builder_);
    e_.builder_.SetInsertPoint(check.yield);
    emit_coro_yield();
    if (!e_.is_terminated())
        e_.builder_.CreateBr(check.turn);
}

void Coroutines::emit_coro_return(llvm::Value* val, TypeId ret_ty)
{
    auto* null_ptr = llvm::ConstantPointerNull::get(e_.ptr_ty_);
    auto* direct_bb =
        llvm::BasicBlock::Create(e_.ctx_, "ret.direct", e_.cur_llvm_fn_);
    auto* task_bb =
        llvm::BasicBlock::Create(e_.ctx_, "ret.task", e_.cur_llvm_fn_);

    llvm::Value* has_slot =
        e_.builder_.CreateICmpNE(e_.coro_ret_slot_, null_ptr);
    e_.builder_.CreateCondBr(has_slot, direct_bb, task_bb);

    e_.builder_.SetInsertPoint(direct_bb);
    if (val != nullptr && !val->getType()->isVoidTy())
        e_.builder_.CreateStore(val, e_.coro_ret_slot_);
    e_.builder_.CreateBr(e_.coro_final_bb_);

    e_.builder_.SetInsertPoint(task_bb);
    llvm::Value* word = e_.encode_word(val, ret_ty);
    e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_coro_mark_result", e_.void_ty_,
                 {e_.ptr_ty_, e_.i64_ty_, e_.i32_ty_}),
        {e_.coro_promise_, word, llvm::ConstantInt::get(e_.i32_ty_, 1)});
    e_.builder_.CreateBr(e_.coro_final_bb_);
}

bool Coroutines::type_drop_suspends(TypeId type) const
{
    std::vector<TypeId> seen;
    return type_drop_suspends_impl(type, seen);
}

bool Coroutines::type_drop_suspends_impl(TypeId type,
                                         std::vector<TypeId>& seen) const
{
    if (type == kInvalidTypeId || std::ranges::contains(seen, type))
        return false;
    seen.push_back(type);
    const auto& kind = e_.hir_.types.get(type).kind;
    if (std::holds_alternative<TaskType>(kind))
        return true;
    if (const auto* st = std::get_if<StructType>(&kind)) {
        const HirStruct& hs = e_.hir_.structs[st->struct_id];
        if (hs.implements_drop) {
            if (const auto it = e_.fn_meta_.find(hs.drop_fn_name);
                it != e_.fn_meta_.end() && it->second->is_suspending)
                return true;
        }
        for (const auto& f : hs.fields) {
            if (type_drop_suspends_impl(f.type, seen))
                return true;
        }
        return false;
    }
    if (const auto* en = std::get_if<EnumType>(&kind)) {
        const HirEnum& he = e_.hir_.enums[en->enum_id];
        for (const auto& v : he.variants) {
            for (const TypeId p : v.payload) {
                if (type_drop_suspends_impl(p, seen))
                    return true;
            }
        }
        return false;
    }
    if (const auto* ar = std::get_if<ArrayType>(&kind))
        return type_drop_suspends_impl(ar->elem, seen);
    if (const auto* tt = std::get_if<TupleType>(&kind)) {
        for (const TypeId el : tt->elems) {
            if (type_drop_suspends_impl(el, seen))
                return true;
        }
        return false;
    }
    if (const auto* ut = std::get_if<UnionType>(&kind)) {
        for (const TypeId m : ut->members) {
            if (type_drop_suspends_impl(m, seen))
                return true;
        }
        return false;
    }
    return false;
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
                CleanupEmitter(e_).own_local(
                    arm.recv_local,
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
        emit_coro_yield();
        e_.builder_.CreateBr(loop_bb);
    }

    e_.control_stack_.pop_back();
    e_.builder_.SetInsertPoint(merge_bb);
    return result_slot != nullptr ? e_.builder_.CreateLoad(rty, result_slot)
                                  : nullptr;
}

} // namespace slang::codegen
