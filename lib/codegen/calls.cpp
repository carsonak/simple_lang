/// @file
/// @brief Calls of functions, and those the compiler provides itself.

#include "calls.hpp"
#include "cleanup.hpp"
#include "channel_emitter.hpp"
#include "coroutine_calls.hpp"
#include "task_emitter.hpp"

#include "slang/support/format.hpp"
#include "formatting.hpp"
#include "hashing.hpp"
#include "intrinsics.hpp"
#include "relocation.hpp"
#include "simd.hpp"
#include "ir_emitter_impl.hpp"
#include "slang/codegen/target_cpu.hpp"

#include "slang/hir/drop_info.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* CallEmitter::emit_call(const HirCall& call, TypeId res_ty)
{
    if (const auto done = Formatting(e_).emit_print_call(call))
        return *done;
    if (call.callee_name == "__slang_panic") {
        Formatting(e_).emit_panic_call(call);
        // Never read, but the code around it may expect a value.
        llvm::Type* type = e_.lower_type(res_ty);
        return type->isVoidTy() ? nullptr : llvm::PoisonValue::get(type);
    }
    if (call.callee_name == "__slang_assert" ||
        call.callee_name == "__slang_check") {
        Formatting(e_).emit_assert_call(call);
        return nullptr;
    }
    if (call.callee_name == "__slang_cpu_has" && call.args.size() == 1) {
        llvm::Value* s = e_.emit_borrow(call.args[0].get());
        llvm::Value* res = e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_cpu_has", e_.i32_ty_, {e_.ptr_ty_, e_.i64_ty_}),
            {e_.builder_.CreateExtractValue(s, 0),
             e_.builder_.CreateExtractValue(s, 1)});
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

    // `cor foo(args...)`: synthesize a thunk unpacking heap-allocated env and spawn onto M:N scheduler.
    if (call.is_coro_spawn && (call.callee_expr != nullptr ||
                               call.callee_name == kInterfaceCall ||
                               e_.fn_map_.contains(call.callee_name))) {
        const auto& task = std::get<TaskType>(e_.hir_.types.get(res_ty).kind);
        return TaskEmitter(e_).emit_start(call, task.result);
    }

    const HirFunction* target = e_.fn_meta_.contains(call.callee_name)
                                    ? e_.fn_meta_.at(call.callee_name)
                                    : nullptr;
    // Foreign and intrinsic functions only look at their arguments.
    const bool lends_args =
        target != nullptr &&
        (target->is_extern || !target->intrinsic_name.empty());
    // A closure made for the call comes first, as written. One in a variable is
    // read last, since the arguments may put another there.
    const bool in_place = call.callee_expr != nullptr &&
                          is_borrowed_value(*call.callee_expr);
    llvm::Value* clo = call.callee_expr != nullptr && !in_place
                           ? e_.emit_borrow(call.callee_expr.get())
                           : nullptr;
    std::vector<llvm::Value*> args;
    if (lends_args) {
        args.resize(call.args.size());
        for (const std::uint32_t i : in_order(call.order, args.size()))
            args[i] = e_.emit_borrow(call.args[i].get());
    } else {
        args = e_.emit_operands(call.args, call.order);
        Relocation(e_).relocate_call_args(call.args, args);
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
        // LLVM knows what copying memory does, and can shorten, merge or
        // remove the copy; a call to the runtime it would have to keep.
        if (meta->is_extern && args.size() == 3 &&
            (meta->name == "slang_rt_mem_copy" || meta->name == "slang_rt_mem_move")) {
            const llvm::MaybeAlign byte(1);
            // The runtime copies nothing for a count below 1; so does this.
            llvm::Value* zero = llvm::ConstantInt::get(args[2]->getType(), 0);
            llvm::Value* count = e_.builder_.CreateSelect(
                e_.builder_.CreateICmpSGT(args[2], zero), args[2], zero);
            if (meta->name == "slang_rt_mem_copy")
                return e_.builder_.CreateMemCpy(args[0], byte, args[1], byte, count);
            return e_.builder_.CreateMemMove(args[0], byte, args[1], byte, count);
        }
        if (e_.in_coro_ && meta->is_suspending && meta->intrinsic_name.empty()) {
            return meta->is_extern
                       ? CoroutineCalls(e_).emit_operation(call.callee_name, args,
                                                           e_.lower_type(res_ty))
                       : CoroutineCalls(e_).emit_call(call.callee_name, args, res_ty);
        }
        llvm::CallInst* ci = e_.builder_.CreateCall(callee, args);
        if (!meta->target_features.empty()) {
            // Never inline a `@[target_feature]` callee into a caller that does
            // not statically guarantee all of its required features.
            const support::TargetInfo info = current_target_info();
            const bool caller_has_all = std::ranges::all_of(
                meta->target_features, [&](const std::string& f) {
                    return info.features.contains(f) ||
                           (e_.cur_hir_fn_ != nullptr &&
                            std::ranges::contains(
                                e_.cur_hir_fn_->target_features, f));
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
    e_.report_internal_error(
        support::format("no code for the call of '{}'", call.callee_name));
    return nullptr;
}

std::optional<llvm::Value*>
CallEmitter::emit_ownership_builtin(const HirCall& call, TypeId res_ty)
{
    if (call.callee_name == "__slang_clone" && call.args.size() == 1)
        return CleanupEmitter(e_).emit_clone(e_.emit_borrow(call.args[0].get()), res_ty);
    if (call.callee_name == "__slang_forget" && call.args.size() == 1) {
        // Nothing reads the value, so a moved variable only loses its flag.
        const auto* moved =
            std::get_if<HirLocalRef>(&call.args[0]->kind);
        if (moved != nullptr && moved->is_move)
            CleanupEmitter(e_).set_flag(e_.local_flags_[moved->local_id], false);
        else
            (void)e_.emit_expr(call.args[0].get());
        return nullptr;
    }
    if (call.callee_name == "__slang_drop" && call.args.size() == 1) {
        const TypeId type = call.args[0]->type;
        if (llvm::Value* v = e_.emit_expr(call.args[0].get())) {
            CleanupEmitter(e_).emit_drop_at(e_.spill(v, "drop.arg"), type,
                         e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_));
        }
        return nullptr;
    }
    if (call.callee_name == "__slang_relocate_in_place" &&
        call.args.size() == 3) {
        llvm::Value* ptr = e_.emit_borrow(call.args[0].get());
        llvm::Value* from = e_.emit_borrow(call.args[1].get());
        llvm::Value* to = e_.emit_borrow(call.args[2].get());
        const TypeId type = call.type_arg;
        if (type_needs_relocate(e_.hir_, type))
            Relocation(e_).emit_relocate_at(ptr, type, from, to);
        return nullptr;
    }
    if (call.callee_name == "__slang_drop_in_place" &&
        call.args.size() == 1) {
        CleanupEmitter(e_).emit_drop_at(e_.emit_borrow(call.args[0].get()), call.type_arg,
                     e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_));
        return nullptr;
    }

    if (call.callee_name == "__slang_region_alloc" &&
        call.args.size() == 2)
        return Relocation(e_).emit_region_alloc(call);

    // Runtime Region / Task helpers
    if (call.callee_name == "slang_rt_region_new") {
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_region_new", e_.ptr_ty_, {}), {});
    }
    if (call.callee_name == "slang_rt_region_with_cap" &&
        !call.args.empty()) {
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_region_with_cap", e_.ptr_ty_, {e_.i64_ty_}),
            {e_.coerce_to_i64(e_.emit_borrow(call.args[0].get()),
                           call.args[0]->type)});
    }
    if (call.callee_name == "slang_rt_chan_new") {
        llvm::Value* cap =
            call.args.empty()
                ? llvm::ConstantInt::get(e_.i64_ty_, 0)
                : e_.coerce_to_i64(e_.emit_borrow(call.args[0].get()),
                                call.args[0]->type);
        return ChannelEmitter(e_).emit_new(
            cap, std::get<ChanType>(e_.hir_.types.get(res_ty).kind).elem);
    }
    if (call.callee_name == "slang_rt_task_wait" && !call.args.empty()) {
        return TaskEmitter(e_).emit_wait(e_.emit_expr(call.args[0].get()), res_ty);
    }
    if (call.callee_name == "slang_rt_task_is_done" && !call.args.empty()) {
        llvm::Value* r = e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_task_is_done", e_.i32_ty_, {e_.ptr_ty_}),
            {e_.emit_borrow(call.args[0].get())});
        return e_.builder_.CreateICmpNE(r, llvm::ConstantInt::get(e_.i32_ty_, 0));
    }
    if (call.callee_name == "slang_rt_task_done_within") {
        return TaskEmitter(e_).emit_done_within(e_.emit_borrow(call.args[0].get()),
                                                e_.emit_expr(call.args[1].get()));
    }
    if (call.callee_name == "slang_rt_task_cancel" && !call.args.empty()) {
        TaskEmitter(e_).emit_cancel(e_.emit_expr(call.args[0].get()));
        return nullptr;
    }
    if (call.callee_name == "slang_rt_task_detach" && !call.args.empty()) {
        e_.builder_.CreateCall(
            e_.rt_fn(call.callee_name, e_.void_ty_, {e_.ptr_ty_}),
            {e_.emit_expr(call.args[0].get())});
        return nullptr;
    }
    if (call.callee_name == "slang_rt_chan_try_recv") {
        const TypeId element =
            std::get<ChanType>(e_.hir_.types.get(call.args[0]->type).kind).elem;
        return ChannelEmitter(e_).emit_try_receive(e_.emit_borrow(call.args[0].get()),
                                                   element, res_ty);
    }
    if (call.callee_name == "slang_rt_chan_close") {
        e_.builder_.CreateCall(e_.rt_fn(call.callee_name, e_.void_ty_, {e_.ptr_ty_}),
                               {e_.emit_borrow(call.args[0].get())});
        return nullptr;
    }
    if (call.callee_name == "slang_rt_chan_is_closed") {
        return e_.builder_.CreateIsNotNull(e_.builder_.CreateCall(
            e_.rt_fn(call.callee_name, e_.i32_ty_, {e_.ptr_ty_}),
            {e_.emit_borrow(call.args[0].get())}));
    }
    if (call.callee_name == "slang_rt_coro_yield") {
        CoroutineCalls(e_).emit_yield();
        return nullptr;
    }
    return std::nullopt;
}

std::optional<llvm::Value*> CallEmitter::emit_memory_builtin(const HirCall& call,
                                                           TypeId res_ty)
{
    if (call.callee_name == "__slang_slice_len" && call.args.size() == 1) {
        const auto& tk = e_.hir_.types.get(call.args[0]->type).kind;
        if (const auto* ar = std::get_if<ArrayType>(&tk))
            return llvm::ConstantInt::get(e_.i64_ty_, ar->length);
        llvm::Value* sv = e_.emit_borrow(call.args[0].get());
        return e_.builder_.CreateExtractValue(sv, 1);
    }
    if (call.callee_name == "__slang_str_as_bytes" &&
        call.args.size() == 1) {
        return e_.emit_borrow(call.args[0].get());
    }
    if (call.callee_name == "__slang_zero") {
        llvm::Type* type = e_.lower_type(res_ty);
        return type->isVoidTy() ? nullptr : llvm::Constant::getNullValue(type);
    }
    if (call.callee_name == "__slang_active_region")
        return e_.builder_.CreateLoad(e_.ptr_ty_, e_.active_region_slot_);
    if (call.callee_name == "__slang_size_of" ||
        call.callee_name == "__slang_align_of") {
        llvm::Type* ty = e_.lower_type(call.type_arg);
        const bool size = call.callee_name == "__slang_size_of";
        // Nothing is stored for a type without values; it fits anywhere.
        const std::uint64_t n =
            ty->isVoidTy()
                ? (size ? 0 : 1)
                : (size ? e_.mod_.getDataLayout().getTypeAllocSize(ty).getFixedValue()
                        : e_.mod_.getDataLayout().getABITypeAlign(ty).value());
        return llvm::ConstantInt::get(e_.i64_ty_, n);
    }
    if (call.callee_name == "__slang_ptr_offset" &&
        call.args.size() == 2) {
        llvm::Value* base = e_.emit_borrow(call.args[0].get());
        llvm::Value* off =
            e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()), call.args[1]->type);
        return e_.builder_.CreateGEP(e_.i8_ty_, base, off);
    }
    if (call.callee_name == "__slang_ptr_read" && call.args.size() == 1) {
        llvm::Value* p = e_.emit_borrow(call.args[0].get());
        if (e_.lower_type(res_ty)->isVoidTy())
            return nullptr;
        return e_.builder_.CreateLoad(e_.lower_type(res_ty), p);
    }
    if (call.callee_name == "__slang_ptr_write" && call.args.size() == 2) {
        llvm::Value* p = e_.emit_borrow(call.args[0].get());
        llvm::Value* v = e_.emit_expr(call.args[1].get());
        if (v != nullptr)
            e_.builder_.CreateStore(v, p);
        return nullptr;
    }
    if (call.callee_name == "__slang_slice_from_raw" &&
        call.args.size() == 2) {
        llvm::Value* p = e_.emit_borrow(call.args[0].get());
        llvm::Value* len =
            e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()), call.args[1]->type);
        llvm::Value* agg = llvm::UndefValue::get(e_.str_ty_);
        agg = e_.builder_.CreateInsertValue(agg, p, 0);
        agg = e_.builder_.CreateInsertValue(agg, len, 1);
        return agg;
    }
    if (call.callee_name == "__slang_string_view")
        return Formatting(e_).emit_string_lend(*call.args[0]);
    if (call.callee_name == "__slang_slice_ptr" && call.args.size() == 1) {
        llvm::Value* s = e_.emit_borrow(call.args[0].get());
        return e_.builder_.CreateExtractValue(s, 0);
    }
    return std::nullopt;
}

std::optional<llvm::Value*> CallEmitter::emit_big_builtin(const HirCall& call)
{
    if (call.callee_name == "slang_rt_bigrat_from_i64" &&
        call.args.size() == 2) {
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_bigrat_from_i64", e_.ptr_ty_, {e_.i64_ty_, e_.i64_ty_}),
            {e_.coerce_to_i64(e_.emit_borrow(call.args[0].get()),
                           call.args[0]->type),
             e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()),
                           call.args[1]->type)});
    }
    if (call.callee_name == "slang_rt_bigfloat_from_i64" &&
        call.args.size() == 2) {
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_bigfloat_from_i64", e_.ptr_ty_, {e_.i64_ty_, e_.i64_ty_}),
            {e_.coerce_to_i64(e_.emit_borrow(call.args[0].get()),
                           call.args[0]->type),
             e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()),
                           call.args[1]->type)});
    }
    if (call.callee_name == "slang_rt_bigfloat_from_f64" &&
        call.args.size() == 2) {
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_bigfloat_from_f64", e_.ptr_ty_, {e_.f64_ty_, e_.i64_ty_}),
            {e_.emit_borrow(call.args[0].get()),
             e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()),
                           call.args[1]->type)});
    }
    if (call.callee_name == "slang_rt_bigfloat_from_bigint" &&
        call.args.size() == 2) {
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_bigfloat_from_bigint", e_.ptr_ty_,
                  {e_.ptr_ty_, e_.i64_ty_}),
            {e_.emit_borrow(call.args[0].get()),
             e_.coerce_to_i64(e_.emit_borrow(call.args[1].get()),
                           call.args[1]->type)});
    }
    if ((call.callee_name == "slang_rt_bigrat_num" ||
         call.callee_name == "slang_rt_bigrat_den") &&
        call.args.size() == 1) {
        return e_.builder_.CreateCall(e_.rt_fn(call.callee_name, e_.ptr_ty_, {e_.ptr_ty_}),
                                   {e_.emit_borrow(call.args[0].get())});
    }
    if (call.callee_name == "slang_rt_bigint_bit_len" && call.args.size() == 1) {
        return e_.builder_.CreateCall(e_.rt_fn(call.callee_name, e_.i64_ty_, {e_.ptr_ty_}),
                                   {e_.emit_borrow(call.args[0].get())});
    }
    if (call.callee_name == "slang_rt_bigfloat_sqrt" &&
        call.args.size() == 1) {
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_bigfloat_sqrt", e_.ptr_ty_, {e_.ptr_ty_}),
            {e_.emit_borrow(call.args[0].get())});
    }
    return std::nullopt;
}

llvm::Value*
CallEmitter::emit_indirect_call(llvm::Value* fn_val,
                              const std::vector<llvm::Value*>& args, TypeId ret)
{
    std::vector<llvm::Value*> full_args{
        e_.builder_.CreateExtractValue(fn_val, 1)};
    full_args.insert(full_args.end(), args.begin(), args.end());
    std::vector<llvm::Type*> params;
    for (llvm::Value* a : full_args)
        params.push_back(a->getType());
    return e_.builder_.CreateCall(
        llvm::FunctionType::get(e_.lower_type(ret), params, false),
        e_.builder_.CreateExtractValue(fn_val, 0), full_args);
}

llvm::Value* CallEmitter::emit_region_argument(const HirCall& call)
{
    return call.region_override != nullptr
               ? e_.emit_borrow(call.region_override.get())
               : llvm::ConstantPointerNull::get(e_.ptr_ty_);
}

llvm::Value* CallEmitter::emit_atomic(std::string_view name,
                                    const std::vector<llvm::Value*>& args,
                                    TypeId res_ty)
{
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
        e_.builder_.CreateAlignedStore(widened(args[1]), args[0], align)
            ->setAtomic(kOrder);
        return nullptr;
    }
    if (name == "atomic_compare_exchange") {
        llvm::Value* result = e_.builder_.CreateAtomicCmpXchg(
            args[0], widened(args[1]), widened(args[2]), align, kOrder, kOrder);
        return e_.builder_.CreateExtractValue(result, 1);
    }
    const auto change = name == "atomic_add"   ? llvm::AtomicRMWInst::Add
                        : name == "atomic_sub" ? llvm::AtomicRMWInst::Sub
                                               : llvm::AtomicRMWInst::Xchg;
    return narrowed(e_.builder_.CreateAtomicRMW(change, args[0], widened(args[1]),
                                             align, kOrder));
}

llvm::Value*
CallEmitter::emit_intrinsic_call(std::string_view iname,
                               const std::vector<llvm::Value*>& args,
                               TypeId res_ty)
{
    if (iname.starts_with("atomic_"))
        return emit_atomic(iname, args, res_ty);
    if (iname == "memory_fence") {
        e_.builder_.CreateFence(llvm::AtomicOrdering::SequentiallyConsistent);
        return nullptr;
    }
    if (iname == "region_alloc_bytes" && args.size() == 3) {
        return e_.builder_.CreateCall(
            e_.rt_fn("slang_rt_region_alloc", e_.ptr_ty_,
                  {e_.ptr_ty_, e_.i64_ty_, e_.i64_ty_}),
            args);
    }
    return IntrinsicsEmitter(e_).emit(iname, args, res_ty);
}

} // namespace slang::codegen
