/// @file
/// @brief Slots, runtime functions, traps, and values passed as one word.

#include "cleanup.hpp"
#include "formatting.hpp"
#include "ir_emitter_impl.hpp"
#include "runtime_attributes.hpp"

#include "slang/hir/drop_info.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>
#include "slang/diag/codes.hpp"

namespace slang::codegen {

using namespace slang::hir;

llvm::AllocaInst* IrEmitter::spill(llvm::Value* val, const char* name)
{
    llvm::AllocaInst* slot = create_entry_alloca(val->getType(), name);
    builder_.CreateStore(val, slot);
    return slot;
}

llvm::AllocaInst* IrEmitter::create_entry_alloca(llvm::Type* ty,
                                                 std::string_view name)
{
    llvm::IRBuilder<> tmp(&cur_llvm_fn_->getEntryBlock(),
                          cur_llvm_fn_->getEntryBlock().begin());
    return tmp.CreateAlloca(ty, nullptr,
                            llvm::StringRef(name.data(), name.size()));
}

llvm::Value* IrEmitter::make_global_cstr(std::string_view text)
{
    return builder_.CreateGlobalString(
        llvm::StringRef(text.data(), text.size()));
}

llvm::Value* IrEmitter::make_slang_str(std::string_view text)
{
    llvm::Value* ptr = make_global_cstr(text);
    llvm::Value* agg = llvm::UndefValue::get(str_ty_);
    agg = builder_.CreateInsertValue(agg, ptr, 0);
    agg = builder_.CreateInsertValue(
        agg, llvm::ConstantInt::get(i64_ty_, text.size()), 1);
    return agg;
}

llvm::FunctionCallee IrEmitter::rt_fn(std::string_view name, llvm::Type* ret,
                                      std::vector<llvm::Type*> params)
{
    auto* ft = llvm::FunctionType::get(ret, params, false);
    llvm::FunctionCallee callee = mod_.getOrInsertFunction(
        llvm::StringRef(name.data(), name.size()), ft);
    if (auto* fn = llvm::dyn_cast<llvm::Function>(callee.getCallee()))
        apply_runtime_attributes(*fn);
    return callee;
}

bool IrEmitter::is_boxed_word(TypeId id)
{
    llvm::Type* ty = lower_type(id);
    if (ty->isVoidTy())
        return false;
    return mod_.getDataLayout().getTypeAllocSize(ty) > 8 ||
           (type_needs_drop(hir_, id) &&
            handle_drop_fn(hir_.types, id).empty());
}

llvm::Value* IrEmitter::encode_word(llvm::Value* val, TypeId id)
{
    if (val == nullptr || val->getType()->isVoidTy())
        return llvm::ConstantInt::get(i64_ty_, 0);
    llvm::Type* ty = val->getType();
    if (is_boxed_word(id)) {
        llvm::Value* box = builder_.CreateCall(
            rt_fn("slang_rt_mem_alloc", ptr_ty_, {i64_ty_}),
            {llvm::ConstantInt::get(
                i64_ty_, mod_.getDataLayout().getTypeAllocSize(ty))});
        builder_.CreateAlignedStore(val, box, payload_align(ty));
        return builder_.CreatePtrToInt(box, i64_ty_);
    }
    llvm::AllocaInst* tmp = create_entry_alloca(i64_ty_, "word.enc");
    builder_.CreateStore(llvm::ConstantInt::get(i64_ty_, 0), tmp);
    builder_.CreateStore(val, tmp);
    return builder_.CreateLoad(i64_ty_, tmp);
}

llvm::Value* IrEmitter::decode_word(llvm::Value* word, TypeId id)
{
    llvm::Type* ty = lower_type(id);
    if (ty->isVoidTy())
        return nullptr;
    if (!is_boxed_word(id)) {
        llvm::AllocaInst* tmp = create_entry_alloca(i64_ty_, "word.dec");
        builder_.CreateStore(word, tmp);
        return builder_.CreateLoad(ty, tmp);
    }
    llvm::AllocaInst* out = create_entry_alloca(ty, "unbox");
    builder_.CreateStore(llvm::Constant::getNullValue(ty), out);
    auto* some_bb =
        llvm::BasicBlock::Create(ctx_, "unbox.some", cur_llvm_fn_);
    auto* end_bb =
        llvm::BasicBlock::Create(ctx_, "unbox.end", cur_llvm_fn_);
    builder_.CreateCondBr(
        builder_.CreateICmpNE(word, llvm::ConstantInt::get(i64_ty_, 0)),
        some_bb, end_bb);
    builder_.SetInsertPoint(some_bb);
    llvm::Value* box = builder_.CreateIntToPtr(word, ptr_ty_);
    builder_.CreateStore(
        builder_.CreateAlignedLoad(ty, box, payload_align(ty)), out);
    builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}), {box});
    builder_.CreateBr(end_bb);
    builder_.SetInsertPoint(end_bb);
    return builder_.CreateLoad(ty, out);
}

llvm::Function* IrEmitter::word_dtor(TypeId id)
{
    const bool boxed = is_boxed_word(id);
    const bool owning = type_needs_drop(hir_, id);
    if (!boxed && !owning)
        return nullptr;
    const std::string name =
        owning ? support::format("__slang_word_drop_{}", hir_.types.to_string(id))
               : "__slang_word_free";
    if (llvm::Function* existing = mod_.getFunction(name))
        return existing;
    return emit_helper_fn(name, void_ty_, {i64_ty_}, [&](llvm::Function* fn) {
        llvm::Value* ptr = boxed
                               ? builder_.CreateIntToPtr(fn->getArg(0), ptr_ty_)
                               : spill(fn->getArg(0), "word");
        if (owning)
            CleanupEmitter(*this).emit_drop_at(ptr, id, llvm::ConstantPointerNull::get(ptr_ty_));
        if (boxed)
            builder_.CreateCall(rt_fn("free", void_ty_, {ptr_ty_}), {ptr});
        builder_.CreateRetVoid();
    });
}

void IrEmitter::emit_require_word(llvm::Value* word, TypeId id,
                                  std::string_view why)
{
    if (!type_needs_drop(hir_, id))
        return;
    auto* none_bb =
        llvm::BasicBlock::Create(ctx_, "word.none", cur_llvm_fn_);
    auto* some_bb =
        llvm::BasicBlock::Create(ctx_, "word.some", cur_llvm_fn_);
    builder_.CreateCondBr(
        builder_.CreateICmpEQ(word, llvm::ConstantInt::get(i64_ty_, 0)),
        none_bb, some_bb);
    builder_.SetInsertPoint(none_bb);
    builder_.CreateCall(
        rt_fn("slang_rt_panic", void_ty_, {ptr_ty_, ptr_ty_}),
        {make_global_cstr(to_string(diag::Code::RT0009)), make_global_cstr(why)});
    builder_.CreateUnreachable();
    builder_.SetInsertPoint(some_bb);
}

void IrEmitter::emit_trap_if(llvm::Value* bad, diag::Code code,
                             std::string_view why)
{
    auto* trap_bb =
        llvm::BasicBlock::Create(ctx_, "check.trap", cur_llvm_fn_);
    auto* ok_bb = llvm::BasicBlock::Create(ctx_, "check.ok", cur_llvm_fn_);
    builder_.CreateCondBr(bad, trap_bb, ok_bb);
    builder_.SetInsertPoint(trap_bb);
    builder_.CreateCall(
        rt_fn("slang_rt_panic", void_ty_, {ptr_ty_, ptr_ty_}),
        {make_global_cstr(to_string(code)),
         make_global_cstr(support::format("{}{}", why, place_line()))});
    builder_.CreateUnreachable();
    builder_.SetInsertPoint(ok_bb);
}

std::string IrEmitter::place_line() const
{
    const source::SourceLocation& at = cur_span_.start;
    if (at.file >= opts_.sources.size())
        return {};
    return support::format("\n  at {}:{}:{}", opts_.sources[at.file]->name(),
                           at.line, at.column);
}

std::string IrEmitter::source_text(source::SourceSpan span) const
{
    if (span.start.file >= opts_.sources.size())
        return {};
    const std::string_view text =
        opts_.sources[span.start.file]->content().substr(span.start.offset,
                                                         span.length);
    std::string line;
    for (const char c : text) {
        const bool is_space = c == ' ' || c == '\t' || c == '\n' || c == '\r';
        if (!is_space)
            line += c;
        else if (!line.empty() && line.back() != ' ')
            line += ' ';
    }
    return line;
}

void IrEmitter::emit_panic(llvm::Value* buf, diag::Code code)
{
    Formatting(*this).emit_append_cstr(buf, place_line());
    builder_.CreateCall(
        rt_fn("slang_rt_fmt_panic", void_ty_, {ptr_ty_, ptr_ty_}),
        {buf, make_global_cstr(to_string(code))});
    builder_.CreateUnreachable();
    // What follows in the source still needs a block to go to.
    builder_.SetInsertPoint(
        llvm::BasicBlock::Create(ctx_, "after.panic", cur_llvm_fn_));
}

llvm::Value* IrEmitter::widen_index(llvm::Value* value, TypeId type)
{
    const unsigned bits = value->getType()->getIntegerBitWidth();
    return builder_.CreateIntCast(
        value, builder_.getIntNTy(std::max(bits, 64U)),
        !is_unsigned_type(type));
}

llvm::Value* IrEmitter::emit_past(llvm::Value* index, llvm::Value* limit,
                                  bool inclusive)
{
    llvm::Value* wide = builder_.CreateZExt(limit, index->getType());
    return inclusive ? builder_.CreateICmpUGT(index, wide)
                     : builder_.CreateICmpUGE(index, wide);
}

llvm::Value* IrEmitter::coerce_to_i64(llvm::Value* v, TypeId ty)
{
    if (v == nullptr || v->getType()->isVoidTy())
        return llvm::ConstantInt::get(i64_ty_, 0);
    if (v->getType() == i64_ty_)
        return v;
    if (v->getType()->isIntegerTy()) {
        const unsigned bw = v->getType()->getIntegerBitWidth();
        if (bw < 64) {
            // `true` is 1, not -1.
            return is_unsigned_type(ty) || ty == hir_.types.bool_ty()
                       ? builder_.CreateZExt(v, i64_ty_)
                       : builder_.CreateSExt(v, i64_ty_);
        }
        return builder_.CreateTrunc(v, i64_ty_);
    }
    if (v->getType()->isPointerTy())
        return builder_.CreatePtrToInt(v, i64_ty_);
    if (v->getType()->isDoubleTy())
        return builder_.CreateBitCast(v, i64_ty_);
    report_internal_error(support::format(
        "internal error: value of type '{}' does not fit a 64-bit word",
        hir_.types.to_string(ty)));
    return llvm::ConstantInt::get(i64_ty_, 0);
}

llvm::Value* IrEmitter::coerce_from_i64(llvm::Value* word, TypeId ty)
{
    llvm::Type* dst = lower_type(ty);
    if (dst == i64_ty_)
        return word;
    if (dst->isIntegerTy()) {
        const unsigned bw = dst->getIntegerBitWidth();
        if (bw < 64)
            return builder_.CreateTrunc(word, dst);
        return is_unsigned_type(ty) ? builder_.CreateZExt(word, dst)
                                    : builder_.CreateSExt(word, dst);
    }
    if (dst->isPointerTy())
        return builder_.CreateIntToPtr(word, dst);
    if (dst->isDoubleTy())
        return builder_.CreateBitCast(word, dst);
    report_internal_error(support::format(
        "internal error: cannot rebuild type '{}' from a 64-bit word",
        hir_.types.to_string(ty)));
    return llvm::Constant::getNullValue(dst);
}

llvm::Value* IrEmitter::emit_checked_fat_ptr(llvm::Value* fat_ptr,
                                             bool check_gen_required)
{
    llvm::Value* payload = builder_.CreateExtractValue(fat_ptr, 0, "payload");
    if (!check_gen_required)
        return payload;
    // 2-instruction runtime generation check: compare fat_ptr.gen vs desc->gen_flags >> 8.
    llvm::Value* desc = builder_.CreateExtractValue(fat_ptr, 1, "desc");
    llvm::Value* expected_gen =
        builder_.CreateExtractValue(fat_ptr, 2, "exp_gen");
    llvm::Value* hdr_word = builder_.CreateLoad(i64_ty_, desc, "hdr_gen");
    llvm::Value* actual_gen =
        builder_.CreateLShr(hdr_word, llvm::ConstantInt::get(i64_ty_, 8));
    llvm::Value* ok = builder_.CreateICmpEQ(actual_gen, expected_gen);

    auto* ok_bb = llvm::BasicBlock::Create(ctx_, "gen.ok", cur_llvm_fn_);
    auto* trap_bb = llvm::BasicBlock::Create(ctx_, "gen.trap", cur_llvm_fn_);
    builder_.CreateCondBr(ok, ok_bb, trap_bb);

    builder_.SetInsertPoint(trap_bb);
    builder_.CreateCall(
        rt_fn("slang_rt_trap_stale_ref", void_ty_, {i64_ty_, i64_ty_}),
        {expected_gen, actual_gen});
    builder_.CreateBr(ok_bb);

    builder_.SetInsertPoint(ok_bb);
    return payload;
}

} // namespace slang::codegen
