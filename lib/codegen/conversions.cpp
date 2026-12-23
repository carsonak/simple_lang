/// @file
/// @brief Conversions between numbers: `as`, and those to and from big ones.

#include "channel_emitter.hpp"
#include "char_range.hpp"
#include "comparison.hpp"
#include "ir_emitter_impl.hpp"
#include "packed.hpp"
#include "task_emitter.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>

#include <cmath>
#include <string_view>

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IrEmitter::emit_to_bigfloat(llvm::Value* value) {
  return builder_.CreateCall(rt_fn("slang_rt_bigfloat_from_f64", ptr_ty_, {f64_ty_, i64_ty_}),
                             {value, llvm::ConstantInt::get(i64_ty_, 0)});
}

llvm::Value* IrEmitter::emit_from_bigint(llvm::Value* big, TypeId dst_ty) {
  if (is_bigrat_type(dst_ty))
    return builder_.CreateCall(rt_fn("slang_rt_bigrat_from_bigint", ptr_ty_, {ptr_ty_}), {big});
  return builder_.CreateCall(rt_fn("slang_rt_bigfloat_from_bigint", ptr_ty_, {ptr_ty_, i64_ty_}),
                             {big, llvm::ConstantInt::get(i64_ty_, 0)});
}

llvm::Value* IrEmitter::emit_from_bigint_temp(llvm::Value* big, TypeId dst_ty) {
  llvm::Value* res = emit_from_bigint(big, dst_ty);
  builder_.CreateCall(rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}), {big});
  return res;
}

llvm::Value* IrEmitter::emit_big_cast(llvm::Value* src, TypeId src_ty, TypeId dst_ty) {
  llvm::Type* const dst = lower_type(dst_ty);
  if (is_big_type(src_ty)) {
    if (is_big_type(dst_ty))
      return emit_from_bigint(src, dst_ty);
    if (dst->isFloatingPointTy()) {
      const std::string_view from = is_bigint_type(src_ty)   ? "bigint"
                                    : is_bigrat_type(src_ty) ? "bigrat"
                                                             : "bigfloat";
      const std::string_view to = dst->isFloatTy() ? "f32" : "f64";
      return builder_.CreateCall(
          rt_fn(support::format("slang_rt_{}_to_{}", from, to), dst, {ptr_ty_}), {src});
    }
    const unsigned words = (dst->getIntegerBitWidth() + 63) / 64;
    llvm::Type* wide = builder_.getIntNTy(words * 64);
    llvm::AllocaInst* buf = create_entry_alloca(wide, "big.words");
    builder_.CreateCall(rt_fn("slang_rt_bigint_to_words", void_ty_, {ptr_ty_, ptr_ty_, i64_ty_}),
                        {src, buf, llvm::ConstantInt::get(i64_ty_, words)});
    return builder_.CreateTrunc(builder_.CreateLoad(wide, buf), dst);
  }

  if (src->getType()->isFloatingPointTy()) {
    llvm::Value* value = builder_.CreateFPCast(src, f64_ty_);
    if (is_bigfloat_type(dst_ty))
      return emit_to_bigfloat(value);
    return builder_.CreateCall(rt_fn("slang_rt_bigint_from_f64", ptr_ty_, {f64_ty_}), {value});
  }
  const bool is_signed = !is_unsigned_type(src_ty);
  const unsigned words = (src->getType()->getIntegerBitWidth() + 63) / 64;
  llvm::Type* wide = builder_.getIntNTy(words * 64);
  llvm::Value* buf = spill(builder_.CreateIntCast(src, wide, is_signed), "big.words");
  llvm::Value* big =
      builder_.CreateCall(rt_fn("slang_rt_bigint_from_words", ptr_ty_, {ptr_ty_, i64_ty_, i32_ty_}),
                          {buf, llvm::ConstantInt::get(i64_ty_, words),
                           llvm::ConstantInt::get(i32_ty_, is_signed ? 1 : 0)});
  return is_bigint_type(dst_ty) ? big : emit_from_bigint_temp(big, dst_ty);
}

llvm::Value* IrEmitter::emit_cast(const HirCast& c, TypeId dst_ty) {
  const TypeId src_ty = c.operand->type;
  if (src_ty == dst_ty)
    return emit_expr(c.operand.get());
  llvm::Value* src = emit_borrow(c.operand.get());

  if (is_big_type(src_ty) || is_big_type(dst_ty))
    return emit_big_cast(src, src_ty, dst_ty);

  // By the types of the source: a tuple of two pointers and a number has the same LLVM type as a
  // pointer that remembers its region.
  const auto remembers_region = [this](TypeId t) {
    const auto* p = std::get_if<PointerType>(&hir_.types.get(t).kind);
    return p != nullptr && p->is_region_fat;
  };
  if (remembers_region(src_ty) && !remembers_region(dst_ty))
    src = emit_checked_fat_ptr(src, true);

  llvm::Type* ldst = lower_type(dst_ty);
  llvm::Type* lsrc = src->getType();
  if (lsrc == ldst && lsrc->isStructTy())
    return src; // A `*mut Shape` as a `*Shape`.
  // A packed struct and an integer of as many bits.
  if (lsrc->isStructTy() && ldst->isIntegerTy())
    return PackedEmitter(*this).value_to_bits(src, src_ty);
  if (lsrc->isIntegerTy() && ldst->isStructTy())
    return PackedEmitter(*this).bits_to_value(src, dst_ty);
  if (lsrc->isIntegerTy() && ldst->isIntegerTy()) {
    const unsigned sb = lsrc->getIntegerBitWidth();
    const unsigned db = ldst->getIntegerBitWidth();
    if (dst_ty == hir_.types.char_ty() && sb > 1 && (sb > 8 || !is_unsigned_type(src_ty))) {
      emit_trap_if(emit_is_no_char(builder_, src, is_unsigned_type(src_ty)), diag::Code::RT0021,
                   "no character has this number");
    }
    if (db == sb)
      return src;
    if (dst_ty == hir_.types.bool_ty())
      return builder_.CreateICmpNE(src, llvm::ConstantInt::get(lsrc, 0));
    if (db < sb)
      return builder_.CreateTrunc(src, ldst);
    return is_unsigned_type(src_ty) || src_ty == hir_.types.bool_ty()
               ? builder_.CreateZExt(src, ldst)
               : builder_.CreateSExt(src, ldst);
  }
  if (lsrc->isIntegerTy() && ldst->isFloatingPointTy()) {
    return is_unsigned_type(src_ty) ? builder_.CreateUIToFP(src, ldst)
                                    : builder_.CreateSIToFP(src, ldst);
  }
  if (lsrc->isFloatingPointTy() && ldst->isIntegerTy()) {
    const unsigned db = ldst->getIntegerBitWidth();
    const bool is_u = is_unsigned_type(dst_ty);
    if (db <= 128) {
      // Out-of-range values become the closest integer and NaN zero.
      return builder_.CreateIntrinsic(
          is_u ? llvm::Intrinsic::fptoui_sat : llvm::Intrinsic::fptosi_sat, {ldst, lsrc}, {src});
    }

    // LLVM 21's SelectionDAG lacks fptosi.sat/fptoui.sat libcalls above 128 bits. Saturate NaN and
    // out-of-range values explicitly, then convert finite in-range doubles through bigint.
    llvm::Value* f64v = lsrc->isDoubleTy() ? src : builder_.CreateFPExt(src, f64_ty_);
    llvm::Function* fn = builder_.GetInsertBlock()->getParent();
    auto* bb_fin = llvm::BasicBlock::Create(ctx_, "f2i.fin", fn);
    auto* bb_conv = llvm::BasicBlock::Create(ctx_, "f2i.conv", fn);
    auto* bb_done = llvm::BasicBlock::Create(ctx_, "f2i.done", fn);
    llvm::Value* zero = llvm::ConstantInt::get(ldst, 0);
    const llvm::APInt smin = llvm::APInt(db, 1).shl(db - 1);
    const llvm::APInt smax = smin - 1;
    llvm::Value* min_int = is_u ? zero : llvm::ConstantInt::get(ldst, smin);
    llvm::Value* max_int =
        is_u ? llvm::ConstantInt::getAllOnesValue(ldst) : llvm::ConstantInt::get(ldst, smax);
    llvm::Value* is_nan = builder_.CreateFCmpUNO(f64v, f64v);
    auto* bb_entry = builder_.GetInsertBlock();
    builder_.CreateCondBr(is_nan, bb_done, bb_fin);

    builder_.SetInsertPoint(bb_fin);
    const double lo = is_u ? 0.0 : -std::ldexp(1.0, static_cast<int>(db - 1));
    const double hi = std::ldexp(1.0, static_cast<int>(is_u ? db : db - 1));
    llvm::Value* is_lo = builder_.CreateFCmpOLT(f64v, llvm::ConstantFP::get(f64_ty_, lo));
    llvm::Value* is_hi = builder_.CreateFCmpOGE(f64v, llvm::ConstantFP::get(f64_ty_, hi));
    llvm::Value* clamped = builder_.CreateSelect(is_lo, min_int, max_int);
    llvm::Value* out_of_range = builder_.CreateOr(is_lo, is_hi);
    builder_.CreateCondBr(out_of_range, bb_done, bb_conv);

    builder_.SetInsertPoint(bb_conv);
    llvm::Value* big =
        builder_.CreateCall(rt_fn("slang_rt_bigint_from_f64", ptr_ty_, {f64_ty_}), {f64v});
    llvm::Value* wide = emit_big_cast(big, hir_.types.bigint_ty(), dst_ty);
    builder_.CreateCall(rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}), {big});
    auto* bb_conv_end = builder_.GetInsertBlock();
    builder_.CreateBr(bb_done);

    builder_.SetInsertPoint(bb_done);
    llvm::PHINode* phi = builder_.CreatePHI(ldst, 3);
    phi->addIncoming(zero, bb_entry);
    phi->addIncoming(clamped, bb_fin);
    phi->addIncoming(wide, bb_conv_end);
    return phi;
  }
  if (lsrc->isFloatingPointTy() && ldst->isFloatingPointTy()) {
    return ldst->isDoubleTy() ? builder_.CreateFPExt(src, ldst) : builder_.CreateFPTrunc(src, ldst);
  }
  if (lsrc->isPointerTy() && ldst->isIntegerTy())
    return builder_.CreatePtrToInt(src, ldst);
  if (lsrc->isIntegerTy() && ldst->isPointerTy())
    return builder_.CreateIntToPtr(src, ldst);
  return src;
}

} // namespace slang::codegen
