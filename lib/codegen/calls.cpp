/// @file
/// @brief Calls of functions, and those the compiler provides itself.

#include "ir_emitter_impl.hpp"

#include "slang/hir/drop_info.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IrEmitter::emit_call(const HirCall& call, TypeId res_ty)
{
    if (const auto done = emit_print_call(call))
        return *done;
    if (call.callee_name == "__slang_panic") {
        emit_panic_call(call);
        // Never read, but the code around it may expect a value.
        llvm::Type* type = lower_type(res_ty);
        return type->isVoidTy() ? nullptr : llvm::PoisonValue::get(type);
    }
    if (call.callee_name == "__slang_assert" ||
        call.callee_name == "__slang_check") {
        emit_assert_call(call);
        return nullptr;
    }
    if (const auto done = emit_ownership_builtin(call, res_ty))
        return *done;
    if (const auto done = emit_memory_builtin(call, res_ty))
        return *done;
    if (const auto done = emit_big_builtin(call))
        return *done;
    if (const auto done = emit_integer_builtin(call, res_ty))
        return *done;

    // `cor foo(args...)`: synthesize a thunk unpacking heap-allocated env and spawn onto M:N scheduler.
    if (call.is_coro_spawn && (call.callee_expr != nullptr ||
                               fn_map_.contains(call.callee_name))) {
        const auto& task = std::get<TaskType>(hir_.types.get(res_ty).kind);
        return emit_coro_spawn(call, task.result);
    }

    const HirFunction* target = fn_meta_.contains(call.callee_name)
                                    ? fn_meta_.at(call.callee_name)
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
                           ? emit_borrow(call.callee_expr.get())
                           : nullptr;
    std::vector<llvm::Value*> args;
    if (lends_args) {
        args.resize(call.args.size());
        for (const std::uint32_t i : in_order(call.order, args.size()))
            args[i] = emit_borrow(call.args[i].get());
    } else {
        args = emit_operands(call.args, call.order);
        relocate_call_args(call.args, args);
    }
    if (in_place)
        clo = emit_borrow(call.callee_expr.get());

    if (!call.callee_name.empty() && fn_meta_.contains(call.callee_name)) {
        const auto* meta = fn_meta_.at(call.callee_name);
        if (!meta->intrinsic_name.empty())
            return emit_intrinsic_call(meta->intrinsic_name, args, res_ty);
    }

    if (!call.callee_name.empty() && fn_map_.contains(call.callee_name)) {
        llvm::Function* callee = fn_map_.at(call.callee_name);
        const auto* meta = fn_meta_.at(call.callee_name);
        if (meta->allocates && meta->name != "main" && !meta->is_extern) {
            args.push_back(emit_region_argument(call));
        }
        return builder_.CreateCall(callee, args);
    }

    if (call.callee_expr != nullptr) {
        args.push_back(emit_region_argument(call));
        return emit_indirect_call(clo, args, res_ty);
    }

    return nullptr;
}

std::optional<llvm::Value*>
IrEmitter::emit_ownership_builtin(const HirCall& call, TypeId res_ty)
{
    if (call.callee_name == "__slang_clone" && call.args.size() == 1)
        return emit_clone(emit_borrow(call.args[0].get()), res_ty);
    if (call.callee_name == "__slang_drop" && call.args.size() == 1) {
        const TypeId type = call.args[0]->type;
        if (llvm::Value* v = emit_expr(call.args[0].get())) {
            emit_drop_at(spill(v, "drop.arg"), type,
                         builder_.CreateLoad(ptr_ty_, active_region_slot_));
        }
        return nullptr;
    }
    if (call.callee_name == "__slang_relocate_in_place" &&
        call.args.size() == 3) {
        llvm::Value* ptr = emit_borrow(call.args[0].get());
        llvm::Value* from = emit_borrow(call.args[1].get());
        llvm::Value* to = emit_borrow(call.args[2].get());
        const TypeId type = call.type_arg;
        if (type_needs_relocate(hir_, type))
            emit_relocate_at(ptr, type, from, to);
        return nullptr;
    }
    if (call.callee_name == "__slang_drop_in_place" &&
        call.args.size() == 1) {
        emit_drop_at(emit_borrow(call.args[0].get()), call.type_arg,
                     builder_.CreateLoad(ptr_ty_, active_region_slot_));
        return nullptr;
    }

    if (call.callee_name == "__slang_region_alloc" &&
        call.args.size() == 2)
        return emit_region_alloc(call);

    // Runtime Region / Task helpers
    if (call.callee_name == "slang_rt_region_new") {
        return builder_.CreateCall(
            rt_fn("slang_rt_region_new", ptr_ty_, {}), {});
    }
    if (call.callee_name == "slang_rt_region_with_cap" &&
        !call.args.empty()) {
        return builder_.CreateCall(
            rt_fn("slang_rt_region_with_cap", ptr_ty_, {i64_ty_}),
            {coerce_to_i64(emit_borrow(call.args[0].get()),
                           call.args[0]->type)});
    }
    if (call.callee_name == "slang_rt_chan_new") {
        llvm::Value* cap =
            call.args.empty()
                ? llvm::ConstantInt::get(i64_ty_, 0)
                : coerce_to_i64(emit_borrow(call.args[0].get()),
                                call.args[0]->type);
        llvm::Value* ch = builder_.CreateCall(
            rt_fn("slang_rt_chan_new", ptr_ty_, {i64_ty_}), {cap});
        if (const auto* ct =
                std::get_if<ChanType>(&hir_.types.get(res_ty).kind)) {
            if (llvm::Function* dtor = word_dtor(ct->elem)) {
                builder_.CreateCall(
                    rt_fn("slang_rt_chan_set_elem_dtor", void_ty_,
                          {ptr_ty_, ptr_ty_}),
                    {ch, dtor});
            }
        }
        return ch;
    }
    if (call.callee_name == "slang_rt_task_wait" && !call.args.empty()) {
        return emit_task_wait(emit_borrow(call.args[0].get()), res_ty);
    }
    if (call.callee_name == "slang_rt_task_is_done" && !call.args.empty()) {
        llvm::Value* r = builder_.CreateCall(
            rt_fn("slang_rt_task_is_done", i32_ty_, {ptr_ty_}),
            {emit_borrow(call.args[0].get())});
        return builder_.CreateICmpNE(r, llvm::ConstantInt::get(i32_ty_, 0));
    }
    if ((call.callee_name == "slang_rt_task_cancel" ||
         call.callee_name == "slang_rt_task_detach") &&
        !call.args.empty()) {
        builder_.CreateCall(
            rt_fn(call.callee_name, void_ty_, {ptr_ty_}),
            {emit_borrow(call.args[0].get())});
        return nullptr;
    }
    return std::nullopt;
}

std::optional<llvm::Value*> IrEmitter::emit_memory_builtin(const HirCall& call,
                                                           TypeId res_ty)
{
    if (call.callee_name == "__slang_slice_len" && call.args.size() == 1) {
        const auto& tk = hir_.types.get(call.args[0]->type).kind;
        if (const auto* ar = std::get_if<ArrayType>(&tk))
            return llvm::ConstantInt::get(i64_ty_, ar->length);
        llvm::Value* sv = emit_borrow(call.args[0].get());
        return builder_.CreateExtractValue(sv, 1);
    }
    if (call.callee_name == "__slang_str_as_bytes" &&
        call.args.size() == 1) {
        return emit_borrow(call.args[0].get());
    }
    if (call.callee_name == "__slang_zero") {
        llvm::Type* type = lower_type(res_ty);
        return type->isVoidTy() ? nullptr : llvm::Constant::getNullValue(type);
    }
    if (call.callee_name == "__slang_active_region")
        return builder_.CreateLoad(ptr_ty_, active_region_slot_);
    if (call.callee_name == "__slang_hash_value" && call.args.size() == 1)
        return emit_hash(emit_borrow(call.args[0].get()),
                         call.args[0]->type);
    if (call.callee_name == "__slang_size_of") {
        llvm::Type* ty = lower_type(call.type_arg);
        const std::uint64_t sz =
            ty->isVoidTy() ? 0 : mod_.getDataLayout().getTypeAllocSize(ty);
        return llvm::ConstantInt::get(i64_ty_, sz);
    }
    if (call.callee_name == "__slang_ptr_offset" &&
        call.args.size() == 2) {
        llvm::Value* base = emit_borrow(call.args[0].get());
        llvm::Value* off =
            coerce_to_i64(emit_borrow(call.args[1].get()), call.args[1]->type);
        return builder_.CreateGEP(i8_ty_, base, off);
    }
    if (call.callee_name == "__slang_ptr_read" && call.args.size() == 1) {
        llvm::Value* p = emit_borrow(call.args[0].get());
        if (lower_type(res_ty)->isVoidTy())
            return nullptr;
        return builder_.CreateLoad(lower_type(res_ty), p);
    }
    if (call.callee_name == "__slang_ptr_write" && call.args.size() == 2) {
        llvm::Value* p = emit_borrow(call.args[0].get());
        llvm::Value* v = emit_expr(call.args[1].get());
        if (v != nullptr)
            builder_.CreateStore(v, p);
        return nullptr;
    }
    if (call.callee_name == "__slang_slice_from_raw" &&
        call.args.size() == 2) {
        llvm::Value* p = emit_borrow(call.args[0].get());
        llvm::Value* len =
            coerce_to_i64(emit_borrow(call.args[1].get()), call.args[1]->type);
        llvm::Value* agg = llvm::UndefValue::get(str_ty_);
        agg = builder_.CreateInsertValue(agg, p, 0);
        agg = builder_.CreateInsertValue(agg, len, 1);
        return agg;
    }
    if (call.callee_name == "__slang_string_view")
        return emit_string_lend(*call.args[0]);
    if (call.callee_name == "__slang_slice_ptr" && call.args.size() == 1) {
        llvm::Value* s = emit_borrow(call.args[0].get());
        return builder_.CreateExtractValue(s, 0);
    }
    return std::nullopt;
}

std::optional<llvm::Value*> IrEmitter::emit_big_builtin(const HirCall& call)
{
    if (call.callee_name == "slang_rt_bigrat_from_i64" &&
        call.args.size() == 2) {
        return builder_.CreateCall(
            rt_fn("slang_rt_bigrat_from_i64", ptr_ty_, {i64_ty_, i64_ty_}),
            {coerce_to_i64(emit_borrow(call.args[0].get()),
                           call.args[0]->type),
             coerce_to_i64(emit_borrow(call.args[1].get()),
                           call.args[1]->type)});
    }
    if (call.callee_name == "slang_rt_bigfloat_from_i64" &&
        call.args.size() == 2) {
        return builder_.CreateCall(
            rt_fn("slang_rt_bigfloat_from_i64", ptr_ty_, {i64_ty_, i64_ty_}),
            {coerce_to_i64(emit_borrow(call.args[0].get()),
                           call.args[0]->type),
             coerce_to_i64(emit_borrow(call.args[1].get()),
                           call.args[1]->type)});
    }
    if (call.callee_name == "slang_rt_bigfloat_from_f64" &&
        call.args.size() == 2) {
        return builder_.CreateCall(
            rt_fn("slang_rt_bigfloat_from_f64", ptr_ty_, {f64_ty_, i64_ty_}),
            {emit_borrow(call.args[0].get()),
             coerce_to_i64(emit_borrow(call.args[1].get()),
                           call.args[1]->type)});
    }
    if (call.callee_name == "slang_rt_bigfloat_from_bigint" &&
        call.args.size() == 2) {
        return builder_.CreateCall(
            rt_fn("slang_rt_bigfloat_from_bigint", ptr_ty_,
                  {ptr_ty_, i64_ty_}),
            {emit_borrow(call.args[0].get()),
             coerce_to_i64(emit_borrow(call.args[1].get()),
                           call.args[1]->type)});
    }
    if (call.callee_name == "slang_rt_bigfloat_sqrt" &&
        call.args.size() == 1) {
        return builder_.CreateCall(
            rt_fn("slang_rt_bigfloat_sqrt", ptr_ty_, {ptr_ty_}),
            {emit_borrow(call.args[0].get())});
    }
    return std::nullopt;
}

llvm::Value*
IrEmitter::emit_indirect_call(llvm::Value* fn_val,
                              const std::vector<llvm::Value*>& args, TypeId ret)
{
    std::vector<llvm::Value*> full_args{
        builder_.CreateExtractValue(fn_val, 1)};
    full_args.insert(full_args.end(), args.begin(), args.end());
    std::vector<llvm::Type*> params;
    for (llvm::Value* a : full_args)
        params.push_back(a->getType());
    return builder_.CreateCall(
        llvm::FunctionType::get(lower_type(ret), params, false),
        builder_.CreateExtractValue(fn_val, 0), full_args);
}

llvm::Value* IrEmitter::emit_hash(llvm::Value* v, TypeId type)
{
    if (type == hir_.types.str_ty()) {
        return builder_.CreateCall(
            rt_fn("slang_rt_hash_bytes", i64_ty_, {ptr_ty_, i64_ty_}),
            {builder_.CreateExtractValue(v, 0),
             builder_.CreateExtractValue(v, 1)});
    }
    if (!v->getType()->isIntegerTy(64))
        v = is_unsigned_type(type) || v->getType()->isIntegerTy(1)
                ? builder_.CreateZExtOrTrunc(v, i64_ty_)
                : builder_.CreateSExtOrTrunc(v, i64_ty_);
    // Multiplying only carries entropy upwards; fold the high half back down
    // so that keys sharing their low bits do not share a slot.
    llvm::Value* h = builder_.CreateMul(
        v, llvm::ConstantInt::get(i64_ty_, 0x9E3779B97F4A7C15ULL));
    return builder_.CreateXor(h, builder_.CreateLShr(h, 32));
}

llvm::Value* IrEmitter::emit_region_argument(const HirCall& call)
{
    return call.region_override != nullptr
               ? emit_borrow(call.region_override.get())
               : llvm::ConstantPointerNull::get(ptr_ty_);
}

llvm::Value*
IrEmitter::emit_intrinsic_call(std::string_view iname,
                               const std::vector<llvm::Value*>& args,
                               TypeId res_ty)
{
    if ((iname == "atomic_load_i64" || iname == "atomic_load_u64") &&
        args.size() == 1) {
        auto* ld = builder_.CreateLoad(i64_ty_, args[0]);
        ld->setAlignment(llvm::Align(8));
        ld->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
        return ld;
    }
    if (iname == "atomic_load_bool" && args.size() == 1) {
        auto* ld = builder_.CreateLoad(i8_ty_, args[0]);
        ld->setAlignment(llvm::Align(1));
        ld->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
        return builder_.CreateICmpNE(ld, llvm::ConstantInt::get(i8_ty_, 0));
    }
    if ((iname == "atomic_store_i64" || iname == "atomic_store_u64") &&
        args.size() == 2) {
        auto* st = builder_.CreateStore(args[1], args[0]);
        st->setAlignment(llvm::Align(8));
        st->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
        return nullptr;
    }
    if (iname == "atomic_store_bool" && args.size() == 2) {
        llvm::Value* v8 = builder_.CreateZExt(args[1], i8_ty_);
        auto* st = builder_.CreateStore(v8, args[0]);
        st->setAlignment(llvm::Align(1));
        st->setAtomic(llvm::AtomicOrdering::SequentiallyConsistent);
        return nullptr;
    }
    if ((iname == "atomic_add_i64" || iname == "atomic_add_u64") &&
        args.size() == 2) {
        return builder_.CreateAtomicRMW(
            llvm::AtomicRMWInst::Add, args[0], args[1], llvm::Align(8),
            llvm::AtomicOrdering::SequentiallyConsistent);
    }
    if ((iname == "atomic_sub_i64" || iname == "atomic_sub_u64") &&
        args.size() == 2) {
        return builder_.CreateAtomicRMW(
            llvm::AtomicRMWInst::Sub, args[0], args[1], llvm::Align(8),
            llvm::AtomicOrdering::SequentiallyConsistent);
    }
    if (iname == "atomic_xchg_bool" && args.size() == 2) {
        llvm::Value* v8 = builder_.CreateZExt(args[1], i8_ty_);
        llvm::Value* prev = builder_.CreateAtomicRMW(
            llvm::AtomicRMWInst::Xchg, args[0], v8, llvm::Align(1),
            llvm::AtomicOrdering::SequentiallyConsistent);
        return builder_.CreateICmpNE(prev,
                                     llvm::ConstantInt::get(i8_ty_, 0));
    }
    if ((iname == "atomic_cmpxchg_i64" || iname == "atomic_cmpxchg_u64") &&
        args.size() == 3) {
        llvm::Value* cmpx = builder_.CreateAtomicCmpXchg(
            args[0], args[1], args[2], llvm::Align(8),
            llvm::AtomicOrdering::SequentiallyConsistent,
            llvm::AtomicOrdering::SequentiallyConsistent);
        if (res_ty == hir_.types.bool_ty())
            return builder_.CreateExtractValue(cmpx, 1);
        llvm::Type* rty = lower_type(res_ty);
        llvm::Value* agg = llvm::UndefValue::get(rty);
        agg = builder_.CreateInsertValue(
            agg, builder_.CreateExtractValue(cmpx, 0), 0);
        agg = builder_.CreateInsertValue(
            agg, builder_.CreateExtractValue(cmpx, 1), 1);
        return agg;
    }
    if (iname == "memory_fence") {
        builder_.CreateFence(llvm::AtomicOrdering::SequentiallyConsistent);
        return nullptr;
    }
    if (iname == "region_alloc_bytes" && args.size() == 3) {
        return builder_.CreateCall(
            rt_fn("slang_rt_region_alloc", ptr_ty_,
                  {ptr_ty_, i64_ty_, i64_ty_}),
            args);
    }
    return nullptr;
}

} // namespace slang::codegen
