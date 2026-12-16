/// @file
/// @brief Operators and conversions between numbers.

#include "ir_emitter_impl.hpp"

#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>

#include <string>
#include <string_view>

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IrEmitter::emit_unary(const HirUnary& u, TypeId res_ty)
{
    if (u.op == ast::UnaryOp::Wait) {
        llvm::Value* task = emit_borrow(u.operand.get());
        return emit_task_wait(task, res_ty);
    }
    if (u.op == ast::UnaryOp::ChanRecv) {
        llvm::Value* ch = emit_borrow(u.operand.get());
        auto* ok_slot = create_entry_alloca(i32_ty_, "recv.ok");
        llvm::Value* word = builder_.CreateCall(
            rt_fn("slang_rt_chan_recv", i64_ty_, {ptr_ty_, ptr_ty_}),
            {ch, ok_slot});
        emit_require_word(word, res_ty, "received from a closed channel");
        return decode_word(word, res_ty);
    }

    if (u.op == ast::UnaryOp::Pos || u.op == ast::UnaryOp::Move)
        return emit_expr(u.operand.get());
    llvm::Value* val = emit_borrow(u.operand.get());
    if (u.op == ast::UnaryOp::Neg) {
        if (is_bigint_type(u.operand->type)) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigint_neg", ptr_ty_, {ptr_ty_}), {val});
        }
        if (is_bigrat_type(u.operand->type)) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigrat_neg", ptr_ty_, {ptr_ty_}), {val});
        }
        if (is_bigfloat_type(u.operand->type)) {
            return builder_.CreateCall(
                rt_fn("slang_rt_bigfloat_neg", ptr_ty_, {ptr_ty_}), {val});
        }
        if (is_float_type(u.operand->type))
            return builder_.CreateFNeg(val);
        return builder_.CreateNeg(val);
    }
    if (u.op == ast::UnaryOp::BitNot && is_bigint_type(res_ty))
        return builder_.CreateCall(
            rt_fn("slang_rt_bigint_not", ptr_ty_, {ptr_ty_}), {val});
    if (u.op == ast::UnaryOp::BitNot || u.op == ast::UnaryOp::Not)
        return builder_.CreateNot(val);
    return val;
}

llvm::Value* IrEmitter::emit_binary(const HirBinary& b)
{
    // Short-circuiting `and` / `or` via basic blocks + PHI.
    if (b.op == ast::BinaryOp::And || b.op == ast::BinaryOp::Or) {
        llvm::Value* lhs = emit_expr(b.lhs.get());
        auto* lhs_bb = builder_.GetInsertBlock();
        auto* rhs_bb =
            llvm::BasicBlock::Create(ctx_, "logic.rhs", cur_llvm_fn_);
        auto* merge_bb =
            llvm::BasicBlock::Create(ctx_, "logic.merge", cur_llvm_fn_);
        if (b.op == ast::BinaryOp::And)
            builder_.CreateCondBr(lhs, rhs_bb, merge_bb);
        else
            builder_.CreateCondBr(lhs, merge_bb, rhs_bb);

        builder_.SetInsertPoint(rhs_bb);
        llvm::Value* rhs = emit_expr(b.rhs.get());
        auto* rhs_end = builder_.GetInsertBlock();
        builder_.CreateBr(merge_bb);

        builder_.SetInsertPoint(merge_bb);
        auto* phi = builder_.CreatePHI(i1_ty_, 2);
        phi->addIncoming(
            b.op == ast::BinaryOp::And ? llvm::ConstantInt::getFalse(ctx_)
                                       : llvm::ConstantInt::getTrue(ctx_),
            lhs_bb);
        phi->addIncoming(rhs, rhs_end);
        return phi;
    }

    llvm::Value* lhs = emit_borrow(b.lhs.get());
    llvm::Value* rhs = emit_borrow(b.rhs.get());
    return emit_binary_values(b.op, b.lhs->type, lhs, rhs);
}

llvm::Value* IrEmitter::emit_ordering(ast::BinaryOp op, llvm::Value* cmp)
{
    llvm::Value* zero = llvm::ConstantInt::get(i32_ty_, 0);
    switch (op) {
    case ast::BinaryOp::Eq: return builder_.CreateICmpEQ(cmp, zero);
    case ast::BinaryOp::Ne: return builder_.CreateICmpNE(cmp, zero);
    case ast::BinaryOp::Lt: return builder_.CreateICmpSLT(cmp, zero);
    case ast::BinaryOp::Le: return builder_.CreateICmpSLE(cmp, zero);
    case ast::BinaryOp::Gt: return builder_.CreateICmpSGT(cmp, zero);
    case ast::BinaryOp::Ge: return builder_.CreateICmpSGE(cmp, zero);
    default: return zero;
    }
}

llvm::Value* IrEmitter::emit_binary_values(ast::BinaryOp op, TypeId operand_ty,
                                           llvm::Value* lhs, llvm::Value* rhs)
{
    if (is_bigint_type(operand_ty)) {
        auto bin_call = [&](std::string_view name) {
            return builder_.CreateCall(
                rt_fn(name, ptr_ty_, {ptr_ty_, ptr_ty_}), {lhs, rhs});
        };
        switch (op) {
        case ast::BinaryOp::Add: return bin_call("slang_rt_bigint_add");
        case ast::BinaryOp::Sub: return bin_call("slang_rt_bigint_sub");
        case ast::BinaryOp::Mul: return bin_call("slang_rt_bigint_mul");
        case ast::BinaryOp::Div: return bin_call("slang_rt_bigint_div");
        case ast::BinaryOp::Mod: return bin_call("slang_rt_bigint_mod");
        case ast::BinaryOp::BitAnd: return bin_call("slang_rt_bigint_and");
        case ast::BinaryOp::BitOr: return bin_call("slang_rt_bigint_or");
        case ast::BinaryOp::BitXor: return bin_call("slang_rt_bigint_xor");
        case ast::BinaryOp::Shl: return bin_call("slang_rt_bigint_shl");
        case ast::BinaryOp::Shr: return bin_call("slang_rt_bigint_shr");
        case ast::BinaryOp::Pow: return bin_call("slang_rt_bigint_pow");
        default: {
            llvm::Value* cmp = builder_.CreateCall(
                rt_fn("slang_rt_bigint_cmp", i32_ty_, {ptr_ty_, ptr_ty_}),
                {lhs, rhs});
            return emit_ordering(op, cmp);
        }
        }
    }

    if (is_bigrat_type(operand_ty) || is_bigfloat_type(operand_ty)) {
        const std::string pfx = is_bigrat_type(operand_ty)
                                    ? "slang_rt_bigrat_"
                                    : "slang_rt_bigfloat_";
        auto bin_call = [&](std::string_view suffix) {
            return builder_.CreateCall(
                rt_fn(pfx + std::string(suffix), ptr_ty_,
                      {ptr_ty_, ptr_ty_}),
                {lhs, rhs});
        };
        switch (op) {
        case ast::BinaryOp::Add: return bin_call("add");
        case ast::BinaryOp::Sub: return bin_call("sub");
        case ast::BinaryOp::Mul: return bin_call("mul");
        case ast::BinaryOp::Div: return bin_call("div");
        default: {
            llvm::Value* cmp = builder_.CreateCall(
                rt_fn(pfx + "cmp", i32_ty_, {ptr_ty_, ptr_ty_}),
                {lhs, rhs});
            return emit_ordering(op, cmp);
        }
        }
    }

    if (operand_ty == hir_.types.str_ty()) {
        llvm::Value* cmp = builder_.CreateCall(
            rt_fn("slang_rt_str_cmp", i32_ty_,
                  {ptr_ty_, i64_ty_, ptr_ty_, i64_ty_}),
            {builder_.CreateExtractValue(lhs, 0),
             builder_.CreateExtractValue(lhs, 1),
             builder_.CreateExtractValue(rhs, 0),
             builder_.CreateExtractValue(rhs, 1)});
        return emit_ordering(op, cmp);
    }

    if (is_float_type(operand_ty)) {
        switch (op) {
        case ast::BinaryOp::Add: return builder_.CreateFAdd(lhs, rhs);
        case ast::BinaryOp::Sub: return builder_.CreateFSub(lhs, rhs);
        case ast::BinaryOp::Mul: return builder_.CreateFMul(lhs, rhs);
        case ast::BinaryOp::Div: return builder_.CreateFDiv(lhs, rhs);
        case ast::BinaryOp::Mod: return builder_.CreateFRem(lhs, rhs);
        case ast::BinaryOp::Pow: {
            auto* pow_fn = llvm::Intrinsic::getOrInsertDeclaration(
                &mod_, llvm::Intrinsic::pow, {lhs->getType()});
            return builder_.CreateCall(pow_fn, {lhs, rhs});
        }
        case ast::BinaryOp::Eq: return builder_.CreateFCmpOEQ(lhs, rhs);
        case ast::BinaryOp::Ne: return builder_.CreateFCmpUNE(lhs, rhs);
        case ast::BinaryOp::Lt: return builder_.CreateFCmpOLT(lhs, rhs);
        case ast::BinaryOp::Le: return builder_.CreateFCmpOLE(lhs, rhs);
        case ast::BinaryOp::Gt: return builder_.CreateFCmpOGT(lhs, rhs);
        case ast::BinaryOp::Ge: return builder_.CreateFCmpOGE(lhs, rhs);
        default: return lhs;
        }
    }

    const bool is_u = is_unsigned_type(operand_ty);
    if (lhs->getType()->isIntegerTy() && rhs->getType()->isIntegerTy() &&
        lhs->getType() != rhs->getType()) {
        const unsigned lw = lhs->getType()->getIntegerBitWidth();
        const unsigned rw = rhs->getType()->getIntegerBitWidth();
        if (lw < rw) {
            lhs = is_u ? builder_.CreateZExt(lhs, rhs->getType())
                       : builder_.CreateSExt(lhs, rhs->getType());
        } else {
            rhs = is_u ? builder_.CreateZExt(rhs, lhs->getType())
                       : builder_.CreateSExt(rhs, lhs->getType());
        }
    }
    switch (op) {
    case ast::BinaryOp::Add: return builder_.CreateAdd(lhs, rhs);
    case ast::BinaryOp::Sub: return builder_.CreateSub(lhs, rhs);
    case ast::BinaryOp::Mul: return builder_.CreateMul(lhs, rhs);
    case ast::BinaryOp::Div: return emit_int_divide(lhs, rhs, is_u, false);
    case ast::BinaryOp::Mod: return emit_int_divide(lhs, rhs, is_u, true);
    case ast::BinaryOp::Pow: return emit_int_power(lhs, rhs, is_u);
    case ast::BinaryOp::BitAnd: return builder_.CreateAnd(lhs, rhs);
    case ast::BinaryOp::BitOr: return builder_.CreateOr(lhs, rhs);
    case ast::BinaryOp::BitXor: return builder_.CreateXor(lhs, rhs);
    case ast::BinaryOp::Shl: return emit_shift(lhs, rhs, false, is_u);
    case ast::BinaryOp::Shr: return emit_shift(lhs, rhs, true, is_u);
    case ast::BinaryOp::Eq: return builder_.CreateICmpEQ(lhs, rhs);
    case ast::BinaryOp::Ne: return builder_.CreateICmpNE(lhs, rhs);
    case ast::BinaryOp::Lt:
        return is_u ? builder_.CreateICmpULT(lhs, rhs)
                    : builder_.CreateICmpSLT(lhs, rhs);
    case ast::BinaryOp::Le:
        return is_u ? builder_.CreateICmpULE(lhs, rhs)
                    : builder_.CreateICmpSLE(lhs, rhs);
    case ast::BinaryOp::Gt:
        return is_u ? builder_.CreateICmpUGT(lhs, rhs)
                    : builder_.CreateICmpSGT(lhs, rhs);
    case ast::BinaryOp::Ge:
        return is_u ? builder_.CreateICmpUGE(lhs, rhs)
                    : builder_.CreateICmpSGE(lhs, rhs);
    default: return lhs;
    }
}

llvm::Value* IrEmitter::emit_int_divide(llvm::Value* lhs, llvm::Value* rhs,
                                        bool is_unsigned, bool remainder)
{
    llvm::Type* type = rhs->getType();
    llvm::Value* zero = llvm::ConstantInt::get(type, 0);
    emit_trap_if(builder_.CreateICmpEQ(rhs, zero), diag::Code::RT0001,
                 "integer division by zero");
    if (is_unsigned) {
        return remainder ? builder_.CreateURem(lhs, rhs)
                         : builder_.CreateUDiv(lhs, rhs);
    }
    // LLVM leaves `MIN / -1` undefined, so -1 never reaches it.
    llvm::Value* negates = builder_.CreateICmpEQ(
        rhs, llvm::Constant::getAllOnesValue(type));
    llvm::Value* safe = builder_.CreateSelect(
        negates, llvm::ConstantInt::get(type, 1), rhs);
    if (remainder) {
        return builder_.CreateSelect(negates, zero,
                                     builder_.CreateSRem(lhs, safe));
    }
    return builder_.CreateSelect(negates, builder_.CreateNeg(lhs),
                                 builder_.CreateSDiv(lhs, safe));
}

llvm::Value* IrEmitter::emit_int_power(llvm::Value* base, llvm::Value* exp,
                                       bool is_unsigned)
{
    llvm::Type* type = base->getType();
    const std::string name =
        support::format("__slang_pow_{}{}", is_unsigned ? 'u' : 'i',
                        type->getIntegerBitWidth());
    llvm::Function* power = mod_.getFunction(name);
    if (power == nullptr) {
        power = emit_helper_fn(name, type, {type, type}, [&](llvm::Function* fn) {
            llvm::Value* zero = llvm::ConstantInt::get(type, 0);
            llvm::Value* one = llvm::ConstantInt::get(type, 1);
            if (!is_unsigned)
                emit_trap_if(builder_.CreateICmpSLT(fn->getArg(1), zero),
                             diag::Code::RT0005, "negative integer exponent");
            // Square and multiply, one bit of the exponent at a time.
            auto* entry = builder_.GetInsertBlock();
            auto* loop = llvm::BasicBlock::Create(ctx_, "pow.loop", fn);
            auto* body = llvm::BasicBlock::Create(ctx_, "pow.body", fn);
            auto* done = llvm::BasicBlock::Create(ctx_, "pow.done", fn);
            builder_.CreateBr(loop);
            builder_.SetInsertPoint(loop);
            auto* result = builder_.CreatePHI(type, 2, "result");
            auto* square = builder_.CreatePHI(type, 2, "square");
            auto* left = builder_.CreatePHI(type, 2, "left");
            builder_.CreateCondBr(builder_.CreateICmpEQ(left, zero), done, body);
            builder_.SetInsertPoint(body);
            llvm::Value* odd = builder_.CreateTrunc(left, builder_.getInt1Ty());
            llvm::Value* next = builder_.CreateSelect(
                odd, builder_.CreateMul(result, square), result);
            result->addIncoming(one, entry);
            result->addIncoming(next, body);
            square->addIncoming(fn->getArg(0), entry);
            square->addIncoming(builder_.CreateMul(square, square), body);
            left->addIncoming(fn->getArg(1), entry);
            left->addIncoming(builder_.CreateLShr(left, one), body);
            builder_.CreateBr(loop);
            builder_.SetInsertPoint(done);
            builder_.CreateRet(result);
        });
    }
    return builder_.CreateCall(power, {base, exp});
}

llvm::Value* IrEmitter::emit_shift(llvm::Value* lhs, llvm::Value* rhs,
                                   bool right, bool is_unsigned)
{
    llvm::Type* type = lhs->getType();
    const unsigned bits = type->getIntegerBitWidth();
    llvm::Value* out = builder_.CreateICmpUGE(
        rhs, llvm::ConstantInt::get(type, bits));
    llvm::Value* zero = llvm::ConstantInt::get(type, 0);
    if (right && !is_unsigned) {
        llvm::Value* amount = builder_.CreateSelect(
            out, llvm::ConstantInt::get(type, bits - 1), rhs);
        return builder_.CreateAShr(lhs, amount);
    }
    llvm::Value* amount = builder_.CreateSelect(out, zero, rhs);
    llvm::Value* shifted = right ? builder_.CreateLShr(lhs, amount)
                                 : builder_.CreateShl(lhs, amount);
    return builder_.CreateSelect(out, zero, shifted);
}

llvm::Value* IrEmitter::emit_to_bigfloat(llvm::Value* value)
{
    return builder_.CreateCall(
        rt_fn("slang_rt_bigfloat_from_f64", ptr_ty_, {f64_ty_, i64_ty_}),
        {value, llvm::ConstantInt::get(i64_ty_, 0)});
}

llvm::Value* IrEmitter::emit_from_bigint(llvm::Value* big, TypeId dst_ty)
{
    if (is_bigrat_type(dst_ty))
        return builder_.CreateCall(
            rt_fn("slang_rt_bigrat_from_bigint", ptr_ty_, {ptr_ty_}), {big});
    return builder_.CreateCall(
        rt_fn("slang_rt_bigfloat_from_bigint", ptr_ty_, {ptr_ty_, i64_ty_}),
        {big, llvm::ConstantInt::get(i64_ty_, 0)});
}

llvm::Value* IrEmitter::emit_from_bigint_temp(llvm::Value* big, TypeId dst_ty)
{
    llvm::Value* res = emit_from_bigint(big, dst_ty);
    builder_.CreateCall(rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}),
                        {big});
    return res;
}

llvm::Value* IrEmitter::emit_big_cast(llvm::Value* src, TypeId src_ty,
                                      TypeId dst_ty)
{
    llvm::Type* const dst = lower_type(dst_ty);
    if (is_big_type(src_ty)) {
        if (is_big_type(dst_ty))
            return emit_from_bigint(src, dst_ty);
        if (dst->isFloatingPointTy()) {
            const std::string_view fn =
                is_bigint_type(src_ty)   ? "slang_rt_bigint_to_f64"
                : is_bigrat_type(src_ty) ? "slang_rt_bigrat_to_f64"
                                         : "slang_rt_bigfloat_to_f64";
            return builder_.CreateFPCast(
                builder_.CreateCall(rt_fn(fn, f64_ty_, {ptr_ty_}), {src}),
                dst);
        }
        const unsigned words = (dst->getIntegerBitWidth() + 63) / 64;
        llvm::Type* wide = builder_.getIntNTy(words * 64);
        llvm::AllocaInst* buf = create_entry_alloca(wide, "big.words");
        builder_.CreateCall(rt_fn("slang_rt_bigint_to_words", void_ty_,
                                  {ptr_ty_, ptr_ty_, i64_ty_}),
                            {src, buf, llvm::ConstantInt::get(i64_ty_, words)});
        return builder_.CreateTrunc(builder_.CreateLoad(wide, buf), dst);
    }

    if (src->getType()->isFloatingPointTy()) {
        llvm::Value* value = builder_.CreateFPCast(src, f64_ty_);
        if (is_bigfloat_type(dst_ty))
            return emit_to_bigfloat(value);
        return builder_.CreateCall(
            rt_fn("slang_rt_bigint_from_f64", ptr_ty_, {f64_ty_}), {value});
    }
    const bool is_signed = !is_unsigned_type(src_ty);
    const unsigned words = (src->getType()->getIntegerBitWidth() + 63) / 64;
    llvm::Type* wide = builder_.getIntNTy(words * 64);
    llvm::Value* buf =
        spill(builder_.CreateIntCast(src, wide, is_signed), "big.words");
    llvm::Value* big = builder_.CreateCall(
        rt_fn("slang_rt_bigint_from_words", ptr_ty_,
              {ptr_ty_, i64_ty_, i32_ty_}),
        {buf, llvm::ConstantInt::get(i64_ty_, words),
         llvm::ConstantInt::get(i32_ty_, is_signed ? 1 : 0)});
    return is_bigint_type(dst_ty) ? big : emit_from_bigint_temp(big, dst_ty);
}

llvm::Value* IrEmitter::emit_cast(const HirCast& c, TypeId dst_ty)
{
    const TypeId src_ty = c.operand->type;
    if (src_ty == dst_ty)
        return emit_expr(c.operand.get());
    llvm::Value* src = emit_borrow(c.operand.get());

    if (is_big_type(src_ty) || is_big_type(dst_ty))
        return emit_big_cast(src, src_ty, dst_ty);

    if (src->getType() == fat_ptr_ty_ && lower_type(dst_ty) != fat_ptr_ty_)
        src = emit_checked_fat_ptr(src, true);

    llvm::Type* ldst = lower_type(dst_ty);
    llvm::Type* lsrc = src->getType();
    if (lsrc->isIntegerTy() && ldst->isIntegerTy()) {
        const unsigned sb = lsrc->getIntegerBitWidth();
        const unsigned db = ldst->getIntegerBitWidth();
        if (db == sb) return src;
        if (db == 1)
            return builder_.CreateICmpNE(
                src, llvm::ConstantInt::get(lsrc, 0));
        if (db < sb) return builder_.CreateTrunc(src, ldst);
        return is_unsigned_type(src_ty) || src_ty == hir_.types.bool_ty()
                   ? builder_.CreateZExt(src, ldst)
                   : builder_.CreateSExt(src, ldst);
    }
    if (lsrc->isIntegerTy() && ldst->isFloatingPointTy()) {
        return is_unsigned_type(src_ty) ? builder_.CreateUIToFP(src, ldst)
                                        : builder_.CreateSIToFP(src, ldst);
    }
    if (lsrc->isFloatingPointTy() && ldst->isIntegerTy()) {
        // Out-of-range values become the closest integer and NaN zero.
        return builder_.CreateIntrinsic(
            is_unsigned_type(dst_ty) ? llvm::Intrinsic::fptoui_sat
                                     : llvm::Intrinsic::fptosi_sat,
            {ldst, lsrc}, {src});
    }
    if (lsrc->isFloatingPointTy() && ldst->isFloatingPointTy()) {
        return ldst->isDoubleTy() ? builder_.CreateFPExt(src, ldst)
                                  : builder_.CreateFPTrunc(src, ldst);
    }
    if (lsrc->isPointerTy() && ldst->isIntegerTy())
        return builder_.CreatePtrToInt(src, ldst);
    if (lsrc->isIntegerTy() && ldst->isPointerTy())
        return builder_.CreateIntToPtr(src, ldst);
    return src;
}

} // namespace slang::codegen
