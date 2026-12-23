/// @file
/// @brief Arithmetic, comparisons and shifts.

#include "slang/ast/operators.hpp"

#include "channel_emitter.hpp"
#include "comparison.hpp"
#include "ir_emitter_impl.hpp"
#include "packed.hpp"
#include "simd.hpp"
#include "task_emitter.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>

#include <array>
#include <string>
#include <string_view>

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IrEmitter::emit_unary(const HirUnary& u, TypeId res_ty) {
  if (u.op == ast::UnaryOp::Wait) {
    llvm::Value* task = emit_expr(u.operand.get());
    return TaskEmitter(*this).emit_wait(task, res_ty);
  }
  if (u.op == ast::UnaryOp::ChanRecv) {
    return ChannelEmitter(*this).emit_receive(emit_borrow(u.operand.get()), res_ty);
  }

  if (u.op == ast::UnaryOp::Pos || u.op == ast::UnaryOp::Move)
    return emit_expr(u.operand.get());
  llvm::Value* val = emit_borrow(u.operand.get());
  if (std::holds_alternative<SimdType>(hir_.types.get(u.operand->type).kind))
    return SimdEmitter(*this).emit_unary(u.op, u.operand->type, val);
  if (u.op == ast::UnaryOp::Neg) {
    if (is_bigint_type(u.operand->type)) {
      return builder_.CreateCall(rt_fn("slang_rt_bigint_neg", ptr_ty_, {ptr_ty_}), {val});
    }
    if (is_bigrat_type(u.operand->type)) {
      return builder_.CreateCall(rt_fn("slang_rt_bigrat_neg", ptr_ty_, {ptr_ty_}), {val});
    }
    if (is_bigfloat_type(u.operand->type)) {
      return builder_.CreateCall(rt_fn("slang_rt_bigfloat_neg", ptr_ty_, {ptr_ty_}), {val});
    }
    if (is_float_type(u.operand->type))
      return builder_.CreateFNeg(val);
    return emit_arithmetic(ast::BinaryOp::Sub, u.operand->type,
                           llvm::Constant::getNullValue(val->getType()), val, "-");
  }
  if (u.op == ast::UnaryOp::BitNot && is_bigint_type(res_ty))
    return builder_.CreateCall(rt_fn("slang_rt_bigint_not", ptr_ty_, {ptr_ty_}), {val});
  if (u.op == ast::UnaryOp::BitNot || u.op == ast::UnaryOp::Not)
    return builder_.CreateNot(val);
  return val;
}

llvm::Value* IrEmitter::emit_binary(const HirBinary& b, TypeId res_ty) {
  // Short-circuiting `and` / `or` via basic blocks + PHI.
  if (b.op == ast::BinaryOp::And || b.op == ast::BinaryOp::Or) {
    llvm::Value* lhs = emit_expr(b.lhs.get());
    auto* lhs_bb = builder_.GetInsertBlock();
    auto* rhs_bb = llvm::BasicBlock::Create(ctx_, "logic.rhs", cur_llvm_fn_);
    auto* merge_bb = llvm::BasicBlock::Create(ctx_, "logic.merge", cur_llvm_fn_);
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
    phi->addIncoming(b.op == ast::BinaryOp::And ? llvm::ConstantInt::getFalse(ctx_)
                                                : llvm::ConstantInt::getTrue(ctx_),
                     lhs_bb);
    phi->addIncoming(rhs, rhs_end);
    return phi;
  }

  if (b.op == ast::BinaryOp::Order || Comparison(*this).is_compared_by_parts(b.lhs->type))
    return Comparison(*this).emit_comparison(b, res_ty);

  llvm::Value* lhs = emit_borrow(b.lhs.get());
  llvm::Value* rhs = emit_borrow(b.rhs.get());
  return emit_binary_values(b.op, b.lhs->type, lhs, rhs);
}

llvm::Value* IrEmitter::emit_ordering(ast::BinaryOp op, llvm::Value* cmp) {
  llvm::Value* zero = llvm::ConstantInt::get(i32_ty_, 0);
  switch (op) {
  case ast::BinaryOp::Eq:
    return builder_.CreateICmpEQ(cmp, zero);
  case ast::BinaryOp::Ne:
    return builder_.CreateICmpNE(cmp, zero);
  case ast::BinaryOp::Lt:
    return builder_.CreateICmpSLT(cmp, zero);
  case ast::BinaryOp::Le:
    return builder_.CreateICmpSLE(cmp, zero);
  case ast::BinaryOp::Gt:
    return builder_.CreateICmpSGT(cmp, zero);
  case ast::BinaryOp::Ge:
    return builder_.CreateICmpSGE(cmp, zero);
  case ast::BinaryOp::Order:
    return cmp;
  default:
    return zero;
  }
}

llvm::Value* IrEmitter::emit_binary_values(ast::BinaryOp op, TypeId operand_ty, llvm::Value* lhs,
                                           llvm::Value* rhs) {
  if (std::holds_alternative<SimdType>(hir_.types.get(operand_ty).kind))
    return SimdEmitter(*this).emit_binary(op, operand_ty, lhs, rhs);
  if (std::holds_alternative<PointerType>(hir_.types.get(operand_ty).kind)) {
    // Only addresses are compared, not what lies beside them.
    if (lhs->getType()->isStructTy())
      lhs = builder_.CreateExtractValue(lhs, 0);
    if (rhs->getType()->isStructTy())
      rhs = builder_.CreateExtractValue(rhs, 0);
  }
  if (is_bigint_type(operand_ty)) {
    auto bin_call = [&](std::string_view name) {
      return builder_.CreateCall(rt_fn(name, ptr_ty_, {ptr_ty_, ptr_ty_}), {lhs, rhs});
    };
    switch (op) {
    case ast::BinaryOp::Add:
      return bin_call("slang_rt_bigint_add");
    case ast::BinaryOp::Sub:
      return bin_call("slang_rt_bigint_sub");
    case ast::BinaryOp::Mul:
      return bin_call("slang_rt_bigint_mul");
    case ast::BinaryOp::Div:
      return bin_call("slang_rt_bigint_div");
    case ast::BinaryOp::Mod:
      return bin_call("slang_rt_bigint_mod");
    case ast::BinaryOp::BitAnd:
      return bin_call("slang_rt_bigint_and");
    case ast::BinaryOp::BitOr:
      return bin_call("slang_rt_bigint_or");
    case ast::BinaryOp::BitXor:
      return bin_call("slang_rt_bigint_xor");
    case ast::BinaryOp::Shl:
      return bin_call("slang_rt_bigint_shl");
    case ast::BinaryOp::Shr:
      return bin_call("slang_rt_bigint_shr");
    case ast::BinaryOp::Pow:
      return bin_call("slang_rt_bigint_pow");
    default: {
      llvm::Value* cmp = builder_.CreateCall(
          rt_fn("slang_rt_bigint_cmp", i32_ty_, {ptr_ty_, ptr_ty_}), {lhs, rhs});
      return emit_ordering(op, cmp);
    }
    }
  }

  if (is_bigrat_type(operand_ty) || is_bigfloat_type(operand_ty)) {
    const std::string pfx = is_bigrat_type(operand_ty) ? "slang_rt_bigrat_" : "slang_rt_bigfloat_";
    auto bin_call = [&](std::string_view suffix) {
      return builder_.CreateCall(rt_fn(pfx + std::string(suffix), ptr_ty_, {ptr_ty_, ptr_ty_}),
                                 {lhs, rhs});
    };
    switch (op) {
    case ast::BinaryOp::Add:
      return bin_call("add");
    case ast::BinaryOp::Sub:
      return bin_call("sub");
    case ast::BinaryOp::Mul:
      return bin_call("mul");
    case ast::BinaryOp::Div:
      return bin_call("div");
    default: {
      llvm::Value* cmp =
          builder_.CreateCall(rt_fn(pfx + "cmp", i32_ty_, {ptr_ty_, ptr_ty_}), {lhs, rhs});
      return emit_ordering(op, cmp);
    }
    }
  }

  if (operand_ty == hir_.types.str_ty()) {
    llvm::Value* cmp = builder_.CreateCall(
        rt_fn("slang_rt_str_cmp", i32_ty_, {ptr_ty_, i64_ty_, ptr_ty_, i64_ty_}),
        {builder_.CreateExtractValue(lhs, 0), builder_.CreateExtractValue(lhs, 1),
         builder_.CreateExtractValue(rhs, 0), builder_.CreateExtractValue(rhs, 1)});
    return emit_ordering(op, cmp);
  }

  if (is_float_type(operand_ty)) {
    switch (op) {
    case ast::BinaryOp::Add:
      return builder_.CreateFAdd(lhs, rhs);
    case ast::BinaryOp::Sub:
      return builder_.CreateFSub(lhs, rhs);
    case ast::BinaryOp::Mul:
      return builder_.CreateFMul(lhs, rhs);
    case ast::BinaryOp::Div:
      return builder_.CreateFDiv(lhs, rhs);
    case ast::BinaryOp::Mod:
      return builder_.CreateFRem(lhs, rhs);
    case ast::BinaryOp::Pow: {
      auto* pow_fn =
          llvm::Intrinsic::getOrInsertDeclaration(&mod_, llvm::Intrinsic::pow, {lhs->getType()});
      return builder_.CreateCall(pow_fn, {lhs, rhs});
    }
    case ast::BinaryOp::Eq:
      return builder_.CreateFCmpOEQ(lhs, rhs);
    case ast::BinaryOp::Ne:
      return builder_.CreateFCmpUNE(lhs, rhs);
    case ast::BinaryOp::Lt:
      return builder_.CreateFCmpOLT(lhs, rhs);
    case ast::BinaryOp::Le:
      return builder_.CreateFCmpOLE(lhs, rhs);
    case ast::BinaryOp::Gt:
      return builder_.CreateFCmpOGT(lhs, rhs);
    case ast::BinaryOp::Ge:
      return builder_.CreateFCmpOGE(lhs, rhs);
    default:
      return lhs;
    }
  }

  // One bit that is set is 1, not -1.
  const bool is_u = is_unsigned_type(operand_ty) || operand_ty == hir_.types.bool_ty();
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
  case ast::BinaryOp::Add:
    return emit_arithmetic(op, operand_ty, lhs, rhs, "+");
  case ast::BinaryOp::Sub:
    return emit_arithmetic(op, operand_ty, lhs, rhs, "-");
  case ast::BinaryOp::Mul:
    return emit_arithmetic(op, operand_ty, lhs, rhs, "*");
  case ast::BinaryOp::Div:
    return emit_int_divide(lhs, rhs, operand_ty, false);
  case ast::BinaryOp::Mod:
    return emit_int_divide(lhs, rhs, operand_ty, true);
  case ast::BinaryOp::Pow:
    return emit_int_power(lhs, rhs, operand_ty);
  case ast::BinaryOp::BitAnd:
    return builder_.CreateAnd(lhs, rhs);
  case ast::BinaryOp::BitOr:
    return builder_.CreateOr(lhs, rhs);
  case ast::BinaryOp::BitXor:
    return builder_.CreateXor(lhs, rhs);
  case ast::BinaryOp::Shl:
    return emit_shift(lhs, rhs, false, is_u);
  case ast::BinaryOp::Shr:
    return emit_shift(lhs, rhs, true, is_u);
  case ast::BinaryOp::Eq:
    return builder_.CreateICmpEQ(lhs, rhs);
  case ast::BinaryOp::Ne:
    return builder_.CreateICmpNE(lhs, rhs);
  case ast::BinaryOp::Lt:
    return is_u ? builder_.CreateICmpULT(lhs, rhs) : builder_.CreateICmpSLT(lhs, rhs);
  case ast::BinaryOp::Le:
    return is_u ? builder_.CreateICmpULE(lhs, rhs) : builder_.CreateICmpSLE(lhs, rhs);
  case ast::BinaryOp::Gt:
    return is_u ? builder_.CreateICmpUGT(lhs, rhs) : builder_.CreateICmpSGT(lhs, rhs);
  case ast::BinaryOp::Ge:
    return is_u ? builder_.CreateICmpUGE(lhs, rhs) : builder_.CreateICmpSGE(lhs, rhs);
  case ast::BinaryOp::Order:
    return builder_.CreateIntrinsic(i32_ty_, is_u ? llvm::Intrinsic::ucmp : llvm::Intrinsic::scmp,
                                    {lhs, rhs});
  default:
    return lhs;
  }
}

IrEmitter::Overflowing IrEmitter::emit_overflowing(ast::BinaryOp op, bool is_unsigned,
                                                   llvm::Value* lhs, llvm::Value* rhs) {
  using enum llvm::Intrinsic::IndependentIntrinsics;
  const auto intrinsic =
      op == ast::BinaryOp::Add   ? (is_unsigned ? uadd_with_overflow : sadd_with_overflow)
      : op == ast::BinaryOp::Sub ? (is_unsigned ? usub_with_overflow : ssub_with_overflow)
                                 : (is_unsigned ? umul_with_overflow : smul_with_overflow);
  llvm::Value* both = builder_.CreateBinaryIntrinsic(intrinsic, lhs, rhs);
  return Overflowing{.value = builder_.CreateExtractValue(both, 0),
                     .overflows = builder_.CreateExtractValue(both, 1)};
}

void IrEmitter::emit_overflow_trap(llvm::Value* overflows, TypeId type, std::string_view symbol) {
  emit_trap_if(overflows, diag::Code::RT0016,
               support::format("the result of '{}' does not fit in '{}'", symbol,
                               hir_.types.to_string(type)));
}

llvm::Value* IrEmitter::emit_arithmetic(ast::BinaryOp op, TypeId type, llvm::Value* lhs,
                                        llvm::Value* rhs, std::string_view symbol) {
  if (opts_.overflow_checks) {
    const auto [value, overflows] = emit_overflowing(op, is_unsigned_type(type), lhs, rhs);
    emit_overflow_trap(overflows, type, symbol);
    return value;
  }
  switch (op) {
  case ast::BinaryOp::Add:
    return builder_.CreateAdd(lhs, rhs);
  case ast::BinaryOp::Sub:
    return builder_.CreateSub(lhs, rhs);
  default:
    return builder_.CreateMul(lhs, rhs);
  }
}

llvm::Value* IrEmitter::emit_int_divide(llvm::Value* lhs, llvm::Value* rhs, TypeId operand_ty,
                                        bool remainder) {
  llvm::Type* type = rhs->getType();
  llvm::Value* zero = llvm::ConstantInt::get(type, 0);
  emit_trap_if(builder_.CreateICmpEQ(rhs, zero), diag::Code::RT0001, "integer division by zero");
  if (is_unsigned_type(operand_ty)) {
    return remainder ? builder_.CreateURem(lhs, rhs) : builder_.CreateUDiv(lhs, rhs);
  }
  // LLVM leaves `MIN / -1` undefined, so -1 never reaches it.
  llvm::Value* negates = builder_.CreateICmpEQ(rhs, llvm::Constant::getAllOnesValue(type));
  if (opts_.overflow_checks && !remainder)
    emit_overflow_trap(builder_.CreateAnd(negates, emit_is_least(lhs)), operand_ty, "/");
  llvm::Value* safe = builder_.CreateSelect(negates, llvm::ConstantInt::get(type, 1), rhs);
  if (remainder) {
    return builder_.CreateSelect(negates, zero, builder_.CreateSRem(lhs, safe));
  }
  return builder_.CreateSelect(negates, builder_.CreateNeg(lhs), builder_.CreateSDiv(lhs, safe));
}

llvm::Value* IrEmitter::emit_is_least(llvm::Value* value) {
  llvm::Type* type = value->getType();
  return builder_.CreateICmpEQ(
      value,
      llvm::ConstantInt::get(type, llvm::APInt::getSignedMinValue(type->getIntegerBitWidth())));
}

llvm::Value* IrEmitter::emit_int_power(llvm::Value* base, llvm::Value* exp, TypeId operand_ty) {
  llvm::Type* type = base->getType();
  const bool is_unsigned = is_unsigned_type(operand_ty);
  const bool checks = opts_.overflow_checks;
  llvm::Value* zero = llvm::ConstantInt::get(type, 0);
  if (!is_unsigned)
    emit_trap_if(builder_.CreateICmpSLT(exp, zero), diag::Code::RT0005,
                 "negative integer exponent");
  const std::string name =
      support::format("__slang_pow_{}{}", is_unsigned ? 'u' : 'i', type->getIntegerBitWidth());
  llvm::Function* power = mod_.getFunction(name);
  if (power == nullptr) {
    // Returns the power, and whether it did not fit.
    llvm::Type* both = llvm::StructType::get(ctx_, {type, i1_ty_});
    power = emit_helper_fn(name, both, {type, type}, [&](llvm::Function* fn) {
      llvm::Value* one = llvm::ConstantInt::get(type, 1);
      const auto times = [&](llvm::Value* a, llvm::Value* b) {
        return checks ? emit_overflowing(ast::BinaryOp::Mul, is_unsigned, a, b)
                      : Overflowing{.value = builder_.CreateMul(a, b),
                                    .overflows = builder_.getFalse()};
      };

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
      auto* lost = builder_.CreatePHI(i1_ty_, 2, "lost");
      builder_.CreateCondBr(builder_.CreateICmpEQ(left, zero), done, body);
      builder_.SetInsertPoint(body);
      llvm::Value* odd = builder_.CreateTrunc(left, i1_ty_);
      const Overflowing product = times(result, square);
      const Overflowing squared = times(square, square);
      llvm::Value* rest = builder_.CreateLShr(left, one);

      // A square that does not fit matters only if it is used later.
      llvm::Value* lost_now = builder_.CreateOr(
          builder_.CreateAnd(odd, product.overflows),
          builder_.CreateAnd(builder_.CreateICmpNE(rest, zero), squared.overflows));
      result->addIncoming(one, entry);
      result->addIncoming(builder_.CreateSelect(odd, product.value, result), body);
      square->addIncoming(fn->getArg(0), entry);
      square->addIncoming(squared.value, body);
      left->addIncoming(fn->getArg(1), entry);
      left->addIncoming(rest, body);
      lost->addIncoming(builder_.getFalse(), entry);
      lost->addIncoming(builder_.CreateOr(lost, lost_now), body);
      builder_.CreateBr(loop);
      builder_.SetInsertPoint(done);
      builder_.CreateAggregateRet(std::array<llvm::Value*, 2>{result, lost}.data(), 2);
    });
  }
  llvm::Value* both = builder_.CreateCall(power, {base, exp});
  if (checks)
    emit_overflow_trap(builder_.CreateExtractValue(both, 1), operand_ty, "**");
  return builder_.CreateExtractValue(both, 0);
}

llvm::Value* IrEmitter::emit_shift(llvm::Value* lhs, llvm::Value* rhs, bool right,
                                   bool is_unsigned) {
  llvm::Type* type = lhs->getType();
  const unsigned bits = type->getIntegerBitWidth();
  llvm::Value* out = builder_.CreateICmpUGE(rhs, llvm::ConstantInt::get(type, bits));
  llvm::Value* zero = llvm::ConstantInt::get(type, 0);
  if (right && !is_unsigned) {
    llvm::Value* amount = builder_.CreateSelect(out, llvm::ConstantInt::get(type, bits - 1), rhs);
    return builder_.CreateAShr(lhs, amount);
  }
  llvm::Value* amount = builder_.CreateSelect(out, zero, rhs);
  llvm::Value* shifted = right ? builder_.CreateLShr(lhs, amount) : builder_.CreateShl(lhs, amount);
  return builder_.CreateSelect(out, zero, shifted);
}

} // namespace slang::codegen
