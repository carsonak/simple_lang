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
#include <utility>
#include <variant>
#include <vector>
#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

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
                               call.callee_name == kInterfaceCall ||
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
        if (meta->intrinsic_name.starts_with("key_"))
            return emit_key_call(call, meta->intrinsic_name, args, res_ty);
        if (!meta->intrinsic_name.empty())
            return emit_intrinsic_call(meta->intrinsic_name, args, res_ty);
    }

    if (!call.callee_name.empty() && fn_map_.contains(call.callee_name)) {
        llvm::Function* callee = fn_map_.at(call.callee_name);
        const auto* meta = fn_meta_.at(call.callee_name);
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
            llvm::Value* count = builder_.CreateSelect(
                builder_.CreateICmpSGT(args[2], zero), args[2], zero);
            if (meta->name == "slang_rt_mem_copy")
                return builder_.CreateMemCpy(args[0], byte, args[1], byte, count);
            return builder_.CreateMemMove(args[0], byte, args[1], byte, count);
        }
        return builder_.CreateCall(callee, args);
    }

    if (call.callee_name == kInterfaceCall) {
        args.push_back(emit_region_argument(call));
        return emit_interface_call(call, std::move(args));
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
    if (call.callee_name == "__slang_forget" && call.args.size() == 1) {
        // Nothing reads the value, so a moved variable only loses its flag.
        const auto* moved =
            std::get_if<HirLocalRef>(&call.args[0]->kind);
        if (moved != nullptr && moved->is_move)
            set_flag(local_flags_[moved->local_id], false);
        else
            (void)emit_expr(call.args[0].get());
        return nullptr;
    }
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
    if (call.callee_name == "__slang_size_of" ||
        call.callee_name == "__slang_align_of") {
        llvm::Type* ty = lower_type(call.type_arg);
        const bool size = call.callee_name == "__slang_size_of";
        // Nothing is stored for a type without values; it fits anywhere.
        const std::uint64_t n =
            ty->isVoidTy()
                ? (size ? 0 : 1)
                : (size ? mod_.getDataLayout().getTypeAllocSize(ty).getFixedValue()
                        : mod_.getDataLayout().getABITypeAlign(ty).value());
        return llvm::ConstantInt::get(i64_ty_, n);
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
    if ((call.callee_name == "slang_rt_bigrat_num" ||
         call.callee_name == "slang_rt_bigrat_den") &&
        call.args.size() == 1) {
        return builder_.CreateCall(rt_fn(call.callee_name, ptr_ty_, {ptr_ty_}),
                                   {emit_borrow(call.args[0].get())});
    }
    if (call.callee_name == "slang_rt_bigint_bit_len" && call.args.size() == 1) {
        return builder_.CreateCall(rt_fn(call.callee_name, i64_ty_, {ptr_ty_}),
                                   {emit_borrow(call.args[0].get())});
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

llvm::Value* IrEmitter::emit_region_argument(const HirCall& call)
{
    return call.region_override != nullptr
               ? emit_borrow(call.region_override.get())
               : llvm::ConstantPointerNull::get(ptr_ty_);
}

llvm::Value* IrEmitter::emit_atomic(std::string_view name,
                                    const std::vector<llvm::Value*>& args,
                                    TypeId res_ty)
{
    constexpr auto kOrder = llvm::AtomicOrdering::SequentiallyConsistent;
    const bool is_load = name == "atomic_load";
    llvm::Type* type = is_load ? lower_type(res_ty) : args[1]->getType();
    // Processors change whole bytes, so a `bool` is handled as the byte it is in.
    const bool is_bit = type->isIntegerTy(1);
    llvm::Type* stored = is_bit ? i8_ty_ : type;
    const llvm::Align align(stored->getIntegerBitWidth() / 8);
    const auto widened = [&](llvm::Value* v) {
        return is_bit ? builder_.CreateZExt(v, i8_ty_) : v;
    };
    const auto narrowed = [&](llvm::Value* v) {
        return is_bit ? builder_.CreateTrunc(v, i1_ty_) : v;
    };
    if (is_load) {
        auto* load = builder_.CreateAlignedLoad(stored, args[0], align);
        load->setAtomic(kOrder);
        return narrowed(load);
    }
    if (name == "atomic_store") {
        builder_.CreateAlignedStore(widened(args[1]), args[0], align)
            ->setAtomic(kOrder);
        return nullptr;
    }
    if (name == "atomic_compare_exchange") {
        llvm::Value* result = builder_.CreateAtomicCmpXchg(
            args[0], widened(args[1]), widened(args[2]), align, kOrder, kOrder);
        return builder_.CreateExtractValue(result, 1);
    }
    const auto change = name == "atomic_add"   ? llvm::AtomicRMWInst::Add
                        : name == "atomic_sub" ? llvm::AtomicRMWInst::Sub
                                               : llvm::AtomicRMWInst::Xchg;
    return narrowed(builder_.CreateAtomicRMW(change, args[0], widened(args[1]),
                                             align, kOrder));
}

llvm::Value*
IrEmitter::emit_intrinsic_call(std::string_view iname,
                               const std::vector<llvm::Value*>& args,
                               TypeId res_ty)
{
    if (iname.starts_with("atomic_"))
        return emit_atomic(iname, args, res_ty);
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
