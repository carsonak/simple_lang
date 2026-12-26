/// @file
/// @brief Calls of functions, and those the compiler provides itself.

#include "calls.hpp"

#include "c_integers.hpp"
#include "channel_emitter.hpp"
#include "cleanup.hpp"
#include "coroutine_calls.hpp"
#include "formatting.hpp"
#include "hashing.hpp"
#include "intrinsics.hpp"
#include "ir_emitter_impl.hpp"
#include "relocation.hpp"
#include "simd.hpp"
#include "task_emitter.hpp"

#include "slang/codegen/target_cpu.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/drop_info.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* CallEmitter::emit_call(const HirCall& call, TypeId res_ty) {
  if (const auto done = Formatting(e_).emit_print_call(call))
    return *done;
  if (call.callee_name == "$slang_panic") {
    Formatting(e_).emit_panic_call(call);
    // Never read, but the code around it may expect a value.
    llvm::Type* type = e_.lower_type(res_ty);
    return type->isVoidTy() ? nullptr : llvm::PoisonValue::get(type);
  }
  if (call.callee_name == "$slang_assert" || call.callee_name == "$slang_check") {
    Formatting(e_).emit_assert_call(call);
    return nullptr;
  }
  if (call.callee_name == "$slang_cpu_has" && call.args.size() == 1) {
    llvm::Value* s = e_.emit_borrow(call.args[0].get());
    llvm::Value* res = e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_cpu_has"), {e_.builder_.CreateExtractValue(s, 0),
                                       e_.for_runtime(e_.builder_.CreateExtractValue(s, 1))});
    return e_.builder_.CreateICmpNE(res, llvm::ConstantInt::get(e_.i32_ty_, 0));
  }
  if (const auto done = emit_ownership_builtin(call, res_ty))
    return *done;
  if (const auto done = emit_memory_builtin(call, res_ty))
    return *done;
  if (const auto done = emit_big_builtin(call))
    return *done;
  if (const auto done = e_.emit_integer_builtin(call, res_ty))
    return *done;
  if (const auto done = SimdEmitter(e_).emit_builtin(call, res_ty))
    return *done;

  // `cor foo(args...)`: synthesize a thunk unpacking heap-allocated env and spawn onto M:N
  // scheduler.
  if (call.is_coro_spawn && (call.callee_expr != nullptr || call.callee_name == kInterfaceCall ||
                             e_.fn_map_.contains(call.callee_name))) {
    const auto& task = std::get<TaskType>(e_.hir_.types.get(res_ty).kind);
    return TaskEmitter(e_).emit_start(call, task.result);
  }

  const HirFunction* target =
      e_.fn_meta_.contains(call.callee_name) ? e_.fn_meta_.at(call.callee_name) : nullptr;
  // Foreign and intrinsic functions only look at their arguments.
  const bool lends_args =
      target != nullptr && (target->is_extern || !target->intrinsic_name.empty());
  // A closure made for the call comes first, as written. One in a variable is read last, since the
  // arguments may put another there.
  const bool in_place = call.callee_expr != nullptr && is_borrowed_value(*call.callee_expr);
  llvm::Value* clo =
      call.callee_expr != nullptr && !in_place ? e_.emit_borrow(call.callee_expr.get()) : nullptr;
  std::vector<llvm::Value*> args;
  if (lends_args) {
    args.resize(call.args.size());
    for (const std::uint32_t i : in_order(call.order, args.size()))
      args[i] = e_.emit_borrow(call.args[i].get());
  } else {
    args = e_.emit_operands(call.args, call.order);
    Relocation(e_).relocate_call_args(call, args);
  }
  if (in_place)
    clo = e_.emit_borrow(call.callee_expr.get());

  if (!call.callee_name.empty() && e_.fn_meta_.contains(call.callee_name)) {
    const auto* meta = e_.fn_meta_.at(call.callee_name);
    if (meta->intrinsic_name.starts_with("key_"))
      return Hashing(e_).emit_key_call(call, meta->intrinsic_name, args, res_ty);
    if (!meta->intrinsic_name.empty())
      return emit_intrinsic_call(meta->intrinsic_name, args, res_ty);
  }

  if (!call.callee_name.empty() && e_.fn_map_.contains(call.callee_name)) {
    llvm::Function* callee = e_.fn_map_.at(call.callee_name);
    const auto* meta = e_.fn_meta_.at(call.callee_name);
    if (meta->allocates && meta->name != "main" && !meta->is_extern) {
      args.push_back(emit_region_argument(call));
    }
    // LLVM knows what copying memory does, and can shorten, merge or remove the copy; a call to the
    // runtime it would have to keep.
    if (meta->is_extern && args.size() == 3 &&
        (meta->name == "slang_rt_mem_copy" || meta->name == "slang_rt_mem_move")) {
      const llvm::MaybeAlign byte(1);
      // The runtime copies nothing for a count below 1; so does this.
      llvm::Value* zero = llvm::ConstantInt::get(args[2]->getType(), 0);
      llvm::Value* count =
          e_.builder_.CreateSelect(e_.builder_.CreateICmpSGT(args[2], zero), args[2], zero);
      if (meta->name == "slang_rt_mem_copy")
        return e_.builder_.CreateMemCpy(args[0], byte, args[1], byte, count);
      return e_.builder_.CreateMemMove(args[0], byte, args[1], byte, count);
    }
    if (e_.in_coro_ && meta->is_suspending && meta->intrinsic_name.empty()) {
      if (meta->is_extern)
        return CoroutineCalls(e_).emit_operation(call.callee_name, args, e_.lower_type(res_ty));
      if (meta->is_inline && meta->body != nullptr && !meta->is_closure_lifted &&
          !meta->allocates && meta->target_features.empty() && !e_.traces_function(meta) &&
          !std::ranges::contains(e_.inlining_fns_, meta)) {
        return emit_inline_coro_call(*meta, args, res_ty);
      }
      return CoroutineCalls(e_).emit_call(call.callee_name, args, res_ty);
    }
    llvm::CallInst* ci = e_.builder_.CreateCall(callee, args);
    add_c_extensions(*ci, call, [this](TypeId type) { return !e_.is_unsigned_type(type); });
    if (!meta->target_features.empty()) {
      // Never inline a `@[target_feature]` callee into a caller that does not statically guarantee
      // all of its required features.
      const support::TargetInfo& info = e_.target_info_;
      const bool caller_has_all =
          std::ranges::all_of(meta->target_features, [&](const std::string& f) {
            return info.features.contains(f) ||
                   (e_.cur_hir_fn_ != nullptr &&
                    std::ranges::contains(e_.cur_hir_fn_->target_features, f));
          });
      if (!caller_has_all)
        ci->setIsNoInline();
    }
    return ci;
  }

  if (call.callee_name == kInterfaceCall) {
    args.push_back(emit_region_argument(call));
    return e_.emit_interface_call(call, std::move(args));
  }

  if (call.callee_expr != nullptr) {
    args.push_back(emit_region_argument(call));
    return CoroutineCalls(e_).emit_indirect_call(clo, args, res_ty);
  }

  // Leaving the call out would make a program that is silently wrong.
  e_.report_internal_error(support::format("no code for the call of '{}'", call.callee_name));
  return nullptr;
}

std::optional<llvm::Value*> CallEmitter::emit_ownership_builtin(const HirCall& call,
                                                                TypeId res_ty) {
  if (call.callee_name == "$slang_clone" && call.args.size() == 1)
    return CleanupEmitter(e_).emit_clone(e_.emit_borrow(call.args[0].get()), res_ty);
  if (call.callee_name == "$slang_forget" && call.args.size() == 1) {
    // Nothing reads the value, so a moved variable only loses its flag.
    const auto* moved = std::get_if<HirLocalRef>(&call.args[0]->kind);
    if (moved != nullptr && moved->is_move)
      CleanupEmitter(e_).set_flag(e_.local_flags_[moved->local_id], false);
    else
      (void)e_.emit_expr(call.args[0].get());
    return nullptr;
  }
  if (call.callee_name == "$slang_drop" && call.args.size() == 1) {
    const TypeId type = call.args[0]->type;
    if (llvm::Value* v = e_.emit_expr(call.args[0].get())) {
      CleanupEmitter(e_).emit_drop_at(e_.spill(v, "drop.arg"), type,
                                      e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_));
    }
    return nullptr;
  }
  if (call.callee_name == "$slang_relocate_in_place" && call.args.size() == 3) {
    llvm::Value* ptr = e_.emit_borrow(call.args[0].get());
    llvm::Value* from = e_.emit_borrow(call.args[1].get());
    llvm::Value* to = e_.emit_borrow(call.args[2].get());
    const TypeId type = call.type_arg;
    if (type_needs_relocate(e_.hir_, type))
      Relocation(e_).emit_relocate_at(ptr, type, from, to);
    return nullptr;
  }
  if (call.callee_name == "$slang_drop_in_place" && call.args.size() == 1) {
    CleanupEmitter(e_).emit_drop_at(e_.emit_borrow(call.args[0].get()), call.type_arg,
                                    e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_));
    return nullptr;
  }

  if (call.callee_name == "$slang_fmt_in_place" && call.args.size() == 2) {
    Formatting format(e_);
    llvm::Value* buf = e_.emit_borrow(call.args[0].get());
    llvm::Value* place = e_.emit_borrow(call.args[1].get());
    format.emit_place_fmt(buf, place, call.type_arg, format.shown_as(Shown::Part));
    return nullptr;
  }

  if (call.callee_name == "$slang_region_alloc" && call.args.size() == 2)
    return Relocation(e_).emit_region_alloc(call);

  // Runtime Region / Task helpers
  if (call.callee_name == "slang_rt_region_new") {
    return e_.builder_.CreateCall(e_.rt_fn("slang_rt_region_new"), {});
  }
  if (call.callee_name == "slang_rt_region_with_cap" && !call.args.empty()) {
    return e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_region_with_cap"),
        {e_.coerce_to_i64(e_.emit_borrow(call.args[0].get()), call.args[0]->type)});
  }
  if (call.callee_name == "slang_rt_chan_new") {
    llvm::Value* cap = call.args.empty() ? llvm::ConstantInt::get(e_.i64_ty_, 0)
                                         : e_.coerce_to_i64(e_.emit_borrow(call.args[0].get()),
                                                            call.args[0]->type);
    return ChannelEmitter(e_).emit_new(cap,
                                       std::get<ChanType>(e_.hir_.types.get(res_ty).kind).elem);
  }
  if (call.callee_name == "slang_rt_task_wait" && !call.args.empty()) {
    return TaskEmitter(e_).emit_wait(e_.emit_expr(call.args[0].get()), res_ty);
  }
  if (call.callee_name == "slang_rt_task_is_done" && !call.args.empty()) {
    llvm::Value* r = e_.builder_.CreateCall(e_.rt_fn("slang_rt_task_is_done"),
                                            {e_.emit_borrow(call.args[0].get())});
    return e_.builder_.CreateICmpNE(r, llvm::ConstantInt::get(e_.i32_ty_, 0));
  }
  if (call.callee_name == "slang_rt_task_done_within") {
    // One after the other: C++ does not say which argument of a call it computes first.
    llvm::Value* task = e_.emit_borrow(call.args[0].get());
    llvm::Value* limit = e_.emit_expr(call.args[1].get());
    return TaskEmitter(e_).emit_done_within(task, limit);
  }
  if (call.callee_name == "slang_rt_task_cancel" && !call.args.empty()) {
    TaskEmitter(e_).emit_cancel(e_.emit_expr(call.args[0].get()));
    return nullptr;
  }
  if (call.callee_name == "slang_rt_task_detach" && !call.args.empty()) {
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_task_detach"), {e_.emit_expr(call.args[0].get())});
    return nullptr;
  }
  if (call.callee_name == "slang_rt_chan_try_recv") {
    const TypeId element = std::get<ChanType>(e_.hir_.types.get(call.args[0]->type).kind).elem;
    return ChannelEmitter(e_).emit_try_receive(e_.emit_borrow(call.args[0].get()), element, res_ty);
  }
  if (call.callee_name == "slang_rt_chan_close") {
    e_.builder_.CreateCall(e_.rt_fn("slang_rt_chan_close"), {e_.emit_borrow(call.args[0].get())});
    return nullptr;
  }
  if (call.callee_name == "slang_rt_chan_is_closed") {
    return e_.builder_.CreateIsNotNull(e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_chan_is_closed"), {e_.emit_borrow(call.args[0].get())}));
  }
  if (call.callee_name == "slang_rt_coro_yield") {
    CoroutineCalls(e_).emit_yield();
    return nullptr;
  }
  return std::nullopt;
}

std::optional<llvm::Value*> CallEmitter::emit_memory_builtin(const HirCall& call, TypeId res_ty) {
  if (call.callee_name == "$slang_slice_len" && call.args.size() == 1) {
    const auto& tk = e_.hir_.types.get(call.args[0]->type).kind;
    if (const auto* ar = std::get_if<ArrayType>(&tk))
      return llvm::ConstantInt::get(e_.size_ty_, ar->length);
    llvm::Value* sv = e_.emit_borrow(call.args[0].get());
    return e_.builder_.CreateExtractValue(sv, 1);
  }
  if (call.callee_name == "$slang_str_as_bytes" && call.args.size() == 1) {
    return e_.emit_borrow(call.args[0].get());
  }
  if (call.callee_name == "$slang_zero") {
    llvm::Type* type = e_.lower_type(res_ty);
    return type->isVoidTy() ? nullptr : llvm::Constant::getNullValue(type);
  }
  if (call.callee_name == "$slang_active_region")
    return e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_);
  if (call.callee_name == "$slang_size_of" || call.callee_name == "$slang_align_of") {
    const auto [size, align] = e_.size_and_align(e_.lower_type(call.type_arg));
    return llvm::ConstantInt::get(e_.size_ty_, call.callee_name == "$slang_size_of" ? size : align);
  }
  if (call.callee_name == "$slang_ptr_offset" && call.args.size() == 2) {
    llvm::Value* base = e_.emit_borrow(call.args[0].get());
    llvm::Value* off = e_.coerce_to_size(e_.emit_borrow(call.args[1].get()), call.args[1]->type);
    return e_.builder_.CreateGEP(e_.i8_ty_, base, off);
  }
  if (call.callee_name == "$slang_ptr_read" && call.args.size() == 1) {
    llvm::Value* p = e_.emit_borrow(call.args[0].get());
    return e_.load_value(res_ty, p);
  }
  if (call.callee_name == "$slang_ptr_write" && call.args.size() == 2) {
    llvm::Value* p = e_.emit_borrow(call.args[0].get());
    llvm::Value* v = e_.emit_expr(call.args[1].get());
    if (v != nullptr)
      e_.builder_.CreateStore(v, p);
    return nullptr;
  }
  if (call.callee_name == "$slang_slice_from_raw" && call.args.size() == 2) {
    llvm::Value* p = e_.emit_borrow(call.args[0].get());
    llvm::Value* len = e_.coerce_to_size(e_.emit_borrow(call.args[1].get()), call.args[1]->type);
    llvm::Value* agg = llvm::UndefValue::get(e_.str_ty_);
    agg = e_.builder_.CreateInsertValue(agg, p, 0);
    agg = e_.builder_.CreateInsertValue(agg, len, 1);
    return agg;
  }
  if (call.callee_name == "$slang_string_view")
    return Formatting(e_).emit_string_lend(*call.args[0]);
  if (call.callee_name == "$slang_split_at" && call.args.size() == 2)
    return emit_split(call, res_ty);
  if (call.callee_name == "$slang_slice_ptr" && call.args.size() == 1) {
    llvm::Value* s = e_.emit_borrow(call.args[0].get());
    return e_.builder_.CreateExtractValue(s, 0);
  }
  return std::nullopt;
}

llvm::Value* CallEmitter::emit_split(const HirCall& call, TypeId parts) {
  const auto& slice = std::get<SliceType>(e_.hir_.types.get(call.args[0]->type).kind);
  llvm::Value* whole = e_.emit_borrow(call.args[0].get());
  llvm::Value* start = e_.builder_.CreateExtractValue(whole, 0);
  llvm::Value* length = e_.builder_.CreateExtractValue(whole, 1);
  llvm::Value* at = e_.widen_index(e_.emit_expr(call.args[1].get()), call.args[1]->type);
  e_.emit_trap_if(e_.emit_past(at, length, true), diag::Code::RT0011, "slice bounds out of range");
  at = e_.builder_.CreateTrunc(at, e_.size_ty_);

  const auto part = [&](llvm::Value* first, llvm::Value* count) {
    llvm::Value* made = llvm::Constant::getNullValue(e_.str_ty_);
    made = e_.builder_.CreateInsertValue(made, first, 0);
    return e_.builder_.CreateInsertValue(made, count, 1);
  };
  llvm::Value* rest = e_.builder_.CreateGEP(e_.storage_type(slice.elem), start, {at});
  llvm::Value* both = llvm::Constant::getNullValue(e_.lower_type(parts));
  both = e_.builder_.CreateInsertValue(both, part(start, at), 0);
  return e_.builder_.CreateInsertValue(both, part(rest, e_.builder_.CreateSub(length, at)), 1);
}

std::optional<llvm::Value*> CallEmitter::emit_big_builtin(const HirCall& call) {
  if (call.callee_name == "slang_rt_bigrat_from_i64" && call.args.size() == 2) {
    return e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_bigrat_from_i64"),
        {e_.coerce_to_i64(e_.emit_borrow(call.args[0].get()), call.args[0]->type),
         e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()), call.args[1]->type)});
  }
  if (call.callee_name == "slang_rt_bigfloat_from_i64" && call.args.size() == 2) {
    return e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_bigfloat_from_i64"),
        {e_.coerce_to_i64(e_.emit_borrow(call.args[0].get()), call.args[0]->type),
         e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()), call.args[1]->type)});
  }
  if (call.callee_name == "slang_rt_bigfloat_from_f64" && call.args.size() == 2) {
    return e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_bigfloat_from_f64"),
        {e_.emit_borrow(call.args[0].get()),
         e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()), call.args[1]->type)});
  }
  if (call.callee_name == "slang_rt_bigfloat_from_bigint" && call.args.size() == 2) {
    return e_.builder_.CreateCall(
        e_.rt_fn("slang_rt_bigfloat_from_bigint"),
        {e_.emit_borrow(call.args[0].get()),
         e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()), call.args[1]->type)});
  }
  if ((call.callee_name == "slang_rt_bigrat_num" || call.callee_name == "slang_rt_bigrat_den") &&
      call.args.size() == 1) {
    return e_.builder_.CreateCall(e_.rt_fn_named(call.callee_name),
                                  {e_.emit_borrow(call.args[0].get())});
  }
  if (call.callee_name == "slang_rt_bigint_bit_len" && call.args.size() == 1) {
    return e_.builder_.CreateCall(e_.rt_fn("slang_rt_bigint_bit_len"),
                                  {e_.emit_borrow(call.args[0].get())});
  }
  if (hir::is_bigfloat_method(call.callee_name)) {
    std::vector<llvm::Value*> numbers;
    numbers.reserve(call.args.size());
    for (const auto& arg : call.args)
      numbers.push_back(e_.emit_borrow(arg.get()));
    return e_.builder_.CreateCall(e_.rt_fn_named(call.callee_name), numbers);
  }
  return std::nullopt;
}

llvm::Value* CallEmitter::emit_indirect_call(llvm::Value* fn_val,
                                             const std::vector<llvm::Value*>& args, TypeId ret) {
  std::vector<llvm::Value*> full_args{e_.builder_.CreateExtractValue(fn_val, 1)};
  full_args.insert(full_args.end(), args.begin(), args.end());
  std::vector<llvm::Type*> params;
  params.reserve(full_args.size());
  for (llvm::Value* a : full_args)
    params.push_back(a->getType());
  return e_.builder_.CreateCall(llvm::FunctionType::get(e_.lower_type(ret), params, false),
                                e_.builder_.CreateExtractValue(fn_val, 0), full_args);
}

llvm::Value* CallEmitter::emit_region_argument(const HirCall& call) {
  return call.region_override != nullptr ? e_.emit_borrow(call.region_override.get())
                                         : llvm::ConstantPointerNull::get(e_.ptr_ty_);
}

llvm::Value* CallEmitter::emit_atomic(std::string_view name, const std::vector<llvm::Value*>& args,
                                      TypeId res_ty) {
  constexpr auto kOrder = llvm::AtomicOrdering::SequentiallyConsistent;
  const bool is_load = name == "atomic_load";
  llvm::Type* type = is_load ? e_.lower_type(res_ty) : args[1]->getType();

  // Processors change whole bytes, so a `bool` is handled as the byte it is in.
  const bool is_bit = type->isIntegerTy(1);
  llvm::Type* stored = is_bit ? e_.i8_ty_ : type;
  const llvm::Align align(stored->getIntegerBitWidth() / 8);
  const auto widened = [&](llvm::Value* v) {
    return is_bit ? e_.builder_.CreateZExt(v, e_.i8_ty_) : v;
  };
  const auto narrowed = [&](llvm::Value* v) {
    return is_bit ? e_.builder_.CreateTrunc(v, e_.i1_ty_) : v;
  };
  if (is_load) {
    auto* load = e_.builder_.CreateAlignedLoad(stored, args[0], align);
    load->setAtomic(kOrder);
    return narrowed(load);
  }
  if (name == "atomic_store") {
    e_.builder_.CreateAlignedStore(widened(args[1]), args[0], align)->setAtomic(kOrder);
    return nullptr;
  }
  if (name == "atomic_compare_exchange") {
    llvm::Value* result = e_.builder_.CreateAtomicCmpXchg(args[0], widened(args[1]),
                                                          widened(args[2]), align, kOrder, kOrder);
    return e_.builder_.CreateExtractValue(result, 1);
  }
  const auto change = name == "atomic_add"   ? llvm::AtomicRMWInst::Add
                      : name == "atomic_sub" ? llvm::AtomicRMWInst::Sub
                                             : llvm::AtomicRMWInst::Xchg;
  return narrowed(e_.builder_.CreateAtomicRMW(change, args[0], widened(args[1]), align, kOrder));
}

llvm::Value* CallEmitter::emit_intrinsic_call(std::string_view iname,
                                              const std::vector<llvm::Value*>& args,
                                              TypeId res_ty) {
  if (iname.starts_with("atomic_"))
    return emit_atomic(iname, args, res_ty);
  if (iname == "memory_fence") {
    e_.builder_.CreateFence(llvm::AtomicOrdering::SequentiallyConsistent);
    return nullptr;
  }
  if (iname == "region_alloc_bytes" && args.size() == 3) {
    return e_.builder_.CreateCall(e_.rt_fn("slang_rt_region_alloc"), args);
  }
  return IntrinsicsEmitter(e_).emit(iname, args, res_ty);
}

llvm::Value* CallEmitter::emit_inline_coro_call(const HirFunction& callee,
                                                const std::vector<llvm::Value*>& args,
                                                TypeId res_ty) {
  llvm::Type* ret_ty = e_.lower_type(res_ty);
  const auto mark_lifetime = [&](const char* intrinsic, llvm::AllocaInst* slot) {
    if (slot == nullptr)
      return;
    const std::uint64_t bytes =
        e_.mod_.getDataLayout().getTypeAllocSize(slot->getAllocatedType()).getFixedValue();
    if (bytes == 0)
      return;
    auto fn = e_.llvm_fn(intrinsic, e_.void_ty_, {e_.i64_ty_, e_.ptr_ty_});
    e_.builder_.CreateCall(fn, {e_.builder_.getInt64(bytes), slot});
  };

  llvm::AllocaInst* result_slot =
      ret_ty->isVoidTy() ? nullptr : e_.create_entry_alloca(ret_ty, "inline.result");
  mark_lifetime("llvm.lifetime.start.p0", result_slot);
  auto* done_bb = llvm::BasicBlock::Create(e_.ctx_, "inline.done", e_.cur_llvm_fn_);

  // Save per-HIR-function emission state while keeping the active coroutine frame and cleanup stack
  // so cancellation on a suspending slow branch destroys both callee and caller locals.
  const HirFunction* saved_hir_fn = std::exchange(e_.cur_hir_fn_, &callee);
  auto saved_slots = std::move(e_.local_slots_);
  auto saved_alias = std::move(e_.alias_slots_);
  auto saved_flags = std::move(e_.local_flags_);
  auto saved_rdepth = std::move(e_.local_region_depth_);
  auto saved_types = std::move(e_.local_types_);
  const HirExpr* saved_block_lived = std::exchange(e_.block_lived_, nullptr);
  auto saved_control = std::move(e_.control_stack_);
  llvm::BasicBlock* saved_ret_bb = std::exchange(e_.inline_return_bb_, done_bb);
  llvm::AllocaInst* saved_ret_slot = std::exchange(e_.inline_result_slot_, result_slot);
  const std::size_t base_depth = e_.cleanups_.size();
  const std::size_t saved_cleanup_base = std::exchange(e_.inline_cleanup_base_, base_depth);
  e_.inlining_fns_.push_back(&callee);

  e_.local_slots_.assign(callee.locals.size(), nullptr);
  e_.local_types_.assign(callee.locals.size(), nullptr);
  e_.alias_slots_.assign(callee.locals.size(), nullptr);
  e_.local_flags_.assign(callee.locals.size(), nullptr);
  e_.local_region_depth_.assign(callee.locals.size(), 0);
  e_.control_stack_.clear();

  for (const HirLocal& local : callee.locals) {
    llvm::Type* lty = e_.storage_type(local.type);
    e_.local_types_[local.id] = lty;
    e_.local_slots_[local.id] = e_.create_entry_alloca(lty, "inline." + local.name);
    mark_lifetime("llvm.lifetime.start.p0", e_.local_slots_[local.id]);
  }
  for (std::size_t i = 0; i < callee.params.size() && i < args.size(); ++i) {
    const LocalId pid = callee.params[i];
    if (args[i] != nullptr && !args[i]->getType()->isVoidTy())
      e_.builder_.CreateStore(args[i], e_.local_slots_[pid]);
    CleanupEmitter(e_).own_local(pid);
  }

  e_.emit_block(*callee.body);
  if (!e_.is_terminated()) {
    CleanupEmitter(e_).emit_cleanups_for_jump(base_depth);
    if (!e_.is_terminated())
      e_.builder_.CreateBr(done_bb);
  }

  auto inlined_slots = std::move(e_.local_slots_);
  e_.inlining_fns_.pop_back();
  e_.cleanups_.resize(base_depth);
  e_.cur_hir_fn_ = saved_hir_fn;
  e_.local_slots_ = std::move(saved_slots);
  e_.alias_slots_ = std::move(saved_alias);
  e_.local_flags_ = std::move(saved_flags);
  e_.local_region_depth_ = std::move(saved_rdepth);
  e_.local_types_ = std::move(saved_types);
  e_.block_lived_ = saved_block_lived;
  e_.control_stack_ = std::move(saved_control);
  e_.inline_return_bb_ = saved_ret_bb;
  e_.inline_result_slot_ = saved_ret_slot;
  e_.inline_cleanup_base_ = saved_cleanup_base;

  e_.builder_.SetInsertPoint(done_bb);
  for (llvm::AllocaInst* slot : inlined_slots)
    mark_lifetime("llvm.lifetime.end.p0", slot);
  if (result_slot == nullptr)
    return nullptr;
  llvm::Value* value = e_.builder_.CreateLoad(ret_ty, result_slot);
  mark_lifetime("llvm.lifetime.end.p0", result_slot);
  return value;
}

} // namespace slang::codegen
