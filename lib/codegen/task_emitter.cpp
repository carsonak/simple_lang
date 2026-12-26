/// @file
/// @brief Emits starting, waiting for and cancelling tasks.

#include "task_emitter.hpp"

#include "c_integers.hpp"
#include "calls.hpp"
#include "cleanup.hpp"
#include "coro_loop_outline.hpp"
#include "coroutine_calls.hpp"
#include "coroutine_frame.hpp"
#include "ir_emitter_impl.hpp"
#include "param_attributes.hpp"
#include "relocation.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/Support/SaveAndRestore.h>

#include <cstddef>
#include <string>
#include <variant>

namespace slang::codegen {

using namespace slang::hir;

void TaskEmitter::emit_coroutine_copy(const HirFunction& fn) {
  llvm::Function* const copy = e_.coro_fn_map_.at(fn.name);
  const OtherFunctionScope scope(e_);
  e_.cur_hir_fn_ = &fn;
  e_.cur_llvm_fn_ = copy;
  e_.local_slots_.assign(fn.locals.size(), nullptr);
  e_.local_types_.assign(fn.locals.size(), nullptr);
  e_.alias_slots_.assign(fn.locals.size(), nullptr);
  e_.local_flags_.assign(fn.locals.size(), nullptr);
  e_.local_region_depth_.assign(fn.locals.size(), 0);
  e_.builder_.SetInsertPoint(llvm::BasicBlock::Create(e_.ctx_, "entry", copy));
  e_.begin_debug_info(fn, *copy);

  mark_coro_alias_hints(*copy, fn, e_.hir_, [this](TypeId t) { return e_.lower_type(t); });
  const unsigned nocell_md = e_.ctx_.getMDKindID(kCoroNoCellLocalMd);
  llvm::MDNode* const empty_md = llvm::MDNode::get(e_.ctx_, {});
  for (const HirLocal& local : fn.locals) {
    e_.local_types_[local.id] = e_.storage_type(local.type);
    llvm::AllocaInst* slot =
        e_.builder_.CreateAlloca(e_.local_types_[local.id], nullptr, local.name);
    if (!local.is_param && !type_holds_cell(e_.hir_, local.type))
      slot->setMetadata(nocell_md, empty_md);
    e_.local_slots_[local.id] = slot;
  }
  e_.active_region_slot_ = e_.builder_.CreateAlloca(e_.ptr_ty_, nullptr, "__active_region");

  // The slots live as long as the function, also while it is stopped: a function that it called may
  // have borrowed one.
  const auto mark_slots = [&](const char* intrinsic) {
    auto mark = e_.llvm_fn(intrinsic, e_.void_ty_, {e_.i64_ty_, e_.ptr_ty_});
    for (const HirLocal& local : fn.locals) {
      const std::uint64_t size =
          e_.mod_.getDataLayout().getTypeAllocSize(e_.local_types_[local.id]).getFixedValue();
      if (size == 0)
        continue; // AddressSanitizer cannot mark it
      e_.builder_.CreateCall(mark, {e_.builder_.getInt64(size), e_.local_slots_[local.id]});
    }
  };
  CoroutineFrame frame(e_);
  frame.begin(*copy, fn.name, [&] {
    mark_slots("llvm.lifetime.start.p0");
    const auto args_before_region = static_cast<unsigned>(1 + fn.params.size());
    const bool takes_region = fn.allocates && fn.name != "main";
    e_.builder_.CreateStore(takes_region
                                ? static_cast<llvm::Value*>(copy->getArg(args_before_region))
                                : llvm::ConstantPointerNull::get(e_.ptr_ty_),
                            e_.active_region_slot_);
    for (std::size_t i = 0; i < fn.params.size(); ++i) {
      e_.builder_.CreateStore(copy->getArg(static_cast<unsigned>(1 + i)),
                              e_.local_slots_[fn.params[i]]);
      CleanupEmitter(e_).own_local(fn.params[i]);
    }
    if (fn.is_closure_lifted && !fn.capture_unpack_locals.empty())
      e_.emit_capture_unpack(fn);
  });

  if (e_.traces_function(&fn)) {
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_trace_enter"), {e_.make_global_cstr(fn.name)});
  }
  if (fn.body != nullptr)
    e_.emit_block(*fn.body);
  if (!e_.is_terminated()) {
    llvm::Type* type = e_.lower_type(fn.ret_type);
    e_.emit_return(type->isVoidTy() ? nullptr : llvm::Constant::getNullValue(type));
  }
  e_.builder_.SetInsertPoint(e_.coro_end_bb_);
  mark_slots("llvm.lifetime.end.p0");
  frame.finish();
}

llvm::Value* TaskEmitter::emit_start(const HirCall& call, TypeId result) {
  const bool is_indirect = call.callee_expr != nullptr;
  const bool is_interface = call.callee_name == kInterfaceCall;
  const HirFunction* callee =
      !is_indirect && !is_interface ? e_.fn_meta_.at(call.callee_name) : nullptr;

  // Operands in the order of the source. A function value is copied: the task may outlive the
  // variable.
  llvm::Value* function_value = nullptr;
  const auto copy_function_value = [&] {
    // What a closure captured can only be seen, and taken out of regions, while it is made.
    const llvm::SaveAndRestore made_here(
        e_.closure_starts_task_, std::holds_alternative<HirClosure>(call.callee_expr->kind));
    function_value = CleanupEmitter(e_).emit_clone(e_.emit_borrow(call.callee_expr.get()),
                                                   call.callee_expr->type);
  };
  const bool is_variable = is_indirect && is_borrowed_value(*call.callee_expr);
  if (is_indirect && !is_variable)
    copy_function_value();
  std::vector<llvm::Value*> args = e_.emit_operands(call.args, call.order);
  for (std::size_t i = 0; i < call.args.size() && i < args.size(); ++i)
    args[i] = Relocation(e_).relocate_for_other_task(args[i], call.args[i]->type);
  if (is_variable)
    copy_function_value();
  if (callee == nullptr || (callee->allocates && callee->name != "main"))
    args.push_back(CallEmitter(e_).emit_region_argument(call));

  llvm::Function* first = nullptr;
  if (callee != nullptr && e_.has_coro_copy(*callee)) {
    first = e_.coro_fn_map_.at(call.callee_name);
  } else {
    if (is_indirect)
      args.push_back(function_value);
    first = emit_wrapper(call, result, args);
  }

  llvm::IRBuilder<>& b = e_.builder_;
  llvm::Type* type = e_.lower_type(result);
  const auto [size, align] = e_.size_and_align(type);
  llvm::Value* destroy_result = llvm::ConstantPointerNull::get(e_.ptr_ty_);
  if (type_needs_drop(e_.hir_, result))
    destroy_result = CleanupEmitter(e_).region_dtor(result);
  llvm::Value* task = b.CreateCall(e_.rt_fn("slang_rt_task_new"),
                                   {b.getInt64(size), b.getInt64(align), destroy_result}, "task");
  args.insert(args.begin(), b.CreateCall(e_.rt_fn("slang_rt_task_result"), {task}));
  llvm::Value* frame = b.CreateCall(first, args, "task.frame");
  b.CreateCall(e_.rt_fn("slang_rt_task_start"), {task, frame});
  return task;
}

/// Makes a coroutine function around a call that cannot be the first function of a task: a plain
/// function, or one that is known at run time only.
llvm::Function* TaskEmitter::emit_wrapper(const HirCall& call, TypeId result,
                                          const std::vector<llvm::Value*>& args) {
  const bool is_indirect = call.callee_expr != nullptr;
  const bool is_interface = call.callee_name == kInterfaceCall;
  const std::string called = is_indirect    ? "a function value"
                             : is_interface ? "an interface method"
                                            : call.callee_name;
  std::vector<llvm::Type*> params{e_.ptr_ty_};
  for (llvm::Value* arg : args)
    params.push_back(arg->getType());
  auto* wrapper = llvm::Function::Create(
      llvm::FunctionType::get(e_.ptr_ty_, params, false), llvm::Function::InternalLinkage,
      support::format("__slang_start_{}$coro", e_.thunk_counter_++), e_.mod_);

  const OtherFunctionScope scope(e_);
  e_.cur_llvm_fn_ = wrapper;
  e_.builder_.SetInsertPoint(llvm::BasicBlock::Create(e_.ctx_, "entry", wrapper));
  e_.active_region_slot_ = e_.create_entry_alloca(e_.ptr_ty_, "__active_region");
  std::vector<llvm::AllocaInst*> slots;
  slots.reserve(args.size());
  for (llvm::Value* arg : args)
    slots.push_back(e_.create_entry_alloca(arg->getType(), "arg"));

  CoroutineFrame frame(e_);
  CleanupEmitter cleanup(e_);
  frame.begin(*wrapper, called, [&] {
    e_.builder_.CreateStore(llvm::ConstantPointerNull::get(e_.ptr_ty_), e_.active_region_slot_);
    for (std::size_t i = 0; i < slots.size(); ++i)
      e_.builder_.CreateStore(wrapper->getArg(static_cast<unsigned>(1 + i)), slots[i]);
    if (is_indirect)
      cleanup.push_drop(call.callee_expr->type, slots.back(), nullptr);
    for (std::size_t i = 0; i < call.args.size(); ++i) {
      if (type_needs_drop(e_.hir_, call.args[i]->type))
        cleanup.push_drop(call.args[i]->type, slots[i], nullptr);
    }
  });

  // From here on the called function owns the arguments; the function value stays ours.
  e_.cleanups_.resize(is_indirect ? 1 : 0);
  std::vector<llvm::Value*> passed;
  passed.reserve(args.size());
  for (std::size_t i = 0; i < args.size(); ++i)
    passed.push_back(e_.builder_.CreateLoad(args[i]->getType(), slots[i]));
  llvm::Value* value = nullptr;
  if (is_indirect) {
    llvm::Value* function_value = passed.back();
    passed.pop_back();
    value = CoroutineCalls(e_).emit_indirect_call(function_value, passed, result,
                                                  /*starts_task=*/true);
  } else if (is_interface) {
    value = e_.emit_interface_call(call, passed, /*starts_task=*/true);
  } else {
    llvm::CallInst* made = e_.builder_.CreateCall(e_.fn_map_.at(call.callee_name), passed);
    add_c_extensions(*made, call, [this](TypeId type) { return !e_.is_unsigned_type(type); });
    value = made;
  }
  cleanup.emit_cleanups_for_jump(0);
  if (!e_.is_terminated())
    frame.emit_return(value);
  frame.finish();
  return wrapper;
}

llvm::Value* TaskEmitter::emit_wait(llvm::Value* task, TypeId result) {
  llvm::Type* type = e_.lower_type(result);
  llvm::Value* place = llvm::ConstantPointerNull::get(e_.ptr_ty_);
  if (!type->isVoidTy())
    place = e_.create_entry_alloca(type, "wait.result");
  llvm::Value* has_result = CoroutineCalls(e_).emit_operation(
      "slang_rt_task_wait", {task, place}, e_.i32_ty_, Cancel::Possible,
      [&] { emit_cancel(task); }); // the handle is still ours then
  e_.emit_trap_if(e_.builder_.CreateIsNull(has_result), diag::Code::RT0009,
                  "waited on a task that was cancelled");
  return type->isVoidTy() ? nullptr : e_.builder_.CreateLoad(type, place);
}

llvm::Value* TaskEmitter::emit_done_within(llvm::Value* task, llvm::Value* nanoseconds) {
  llvm::Value* is_done = CoroutineCalls(e_).emit_operation(
      "slang_rt_task_done_within", {task, nanoseconds}, e_.i32_ty_, Cancel::Possible);
  return e_.builder_.CreateIsNotNull(is_done);
}

void TaskEmitter::emit_cancel(llvm::Value* task) {
  (void)CoroutineCalls(e_).emit_operation("slang_rt_task_drop", {task}, e_.void_ty_,
                                          Cancel::Impossible);
}

} // namespace slang::codegen
