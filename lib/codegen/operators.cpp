/// @file
/// @brief Operators and conversions between numbers.

#include "comparison.hpp"
#include "coroutines.hpp"
#include "packed.hpp"
#include "simd.hpp"
#include "ir_emitter_impl.hpp"

#include "slang/support/format.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Intrinsics.h>

#include <algorithm>
#include <cmath>
#include <array>
#include <string>
#include <string_view>
#include "slang/diag/codes.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/expressions.hpp"

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IrEmitter::emit_unary(const HirUnary& u, TypeId res_ty)
{
    if (u.op == ast::UnaryOp::Wait) {
        llvm::Value* task = emit_borrow(u.operand.get());
        return Coroutines(*this).emit_task_wait(task, res_ty);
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
    if (std::holds_alternative<SimdType>(
            hir_.types.get(u.operand->type).kind))
        return SimdEmitter(*this).emit_unary(u.op, u.operand->type, val);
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
        return emit_arithmetic(ast::BinaryOp::Sub, u.operand->type,
                               llvm::Constant::getNullValue(val->getType()),
                               val, "-");
    }
    if (u.op == ast::UnaryOp::BitNot && is_bigint_type(res_ty))
        return builder_.CreateCall(
            rt_fn("slang_rt_bigint_not", ptr_ty_, {ptr_ty_}), {val});
    if (u.op == ast::UnaryOp::BitNot || u.op == ast::UnaryOp::Not)
        return builder_.CreateNot(val);
    return val;
}

llvm::Value* IrEmitter::emit_binary(const HirBinary& b, TypeId res_ty)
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

    if (b.op == ast::BinaryOp::Order || Comparison(*this).is_compared_by_parts(b.lhs->type))
        return Comparison(*this).emit_comparison(b, res_ty);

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
    case ast::BinaryOp::Order: return cmp;
    default: return zero;
    }
}

llvm::Value* IrEmitter::emit_binary_values(ast::BinaryOp op, TypeId operand_ty,
                                           llvm::Value* lhs, llvm::Value* rhs)
{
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

    // One bit that is set is 1, not -1.
    const bool is_u =
        is_unsigned_type(operand_ty) || operand_ty == hir_.types.bool_ty();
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
    case ast::BinaryOp::Pow: return emit_int_power(lhs, rhs, operand_ty);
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
    case ast::BinaryOp::Order:
        return builder_.CreateIntrinsic(
            i32_ty_, is_u ? llvm::Intrinsic::ucmp : llvm::Intrinsic::scmp,
            {lhs, rhs});
    default: return lhs;
    }
}

IrEmitter::Overflowing
IrEmitter::emit_overflowing(ast::BinaryOp op, bool is_unsigned,
                            llvm::Value* lhs, llvm::Value* rhs)
{
    using enum llvm::Intrinsic::IndependentIntrinsics;
    const auto intrinsic =
        op == ast::BinaryOp::Add
            ? (is_unsigned ? uadd_with_overflow : sadd_with_overflow)
        : op == ast::BinaryOp::Sub
            ? (is_unsigned ? usub_with_overflow : ssub_with_overflow)
            : (is_unsigned ? umul_with_overflow : smul_with_overflow);
    llvm::Value* both = builder_.CreateBinaryIntrinsic(intrinsic, lhs, rhs);
    return Overflowing{.value = builder_.CreateExtractValue(both, 0),
                       .overflows = builder_.CreateExtractValue(both, 1)};
}

void IrEmitter::emit_overflow_trap(llvm::Value* overflows, TypeId type,
                                   std::string_view symbol)
{
    emit_trap_if(overflows, diag::Code::RT0016,
                 support::format("the result of '{}' does not fit in '{}'",
                                 symbol, hir_.types.to_string(type)));
}

llvm::Value* IrEmitter::emit_arithmetic(ast::BinaryOp op, TypeId type,
                                        llvm::Value* lhs, llvm::Value* rhs,
                                        std::string_view symbol)
{
    if (opts_.overflow_checks) {
        const auto [value, overflows] =
            emit_overflowing(op, is_unsigned_type(type), lhs, rhs);
        emit_overflow_trap(overflows, type, symbol);
        return value;
    }
    switch (op) {
    case ast::BinaryOp::Add: return builder_.CreateAdd(lhs, rhs);
    case ast::BinaryOp::Sub: return builder_.CreateSub(lhs, rhs);
    default: return builder_.CreateMul(lhs, rhs);
    }
}

llvm::Value* IrEmitter::emit_int_divide(llvm::Value* lhs, llvm::Value* rhs,
                                        TypeId operand_ty, bool remainder)
{
    llvm::Type* type = rhs->getType();
    llvm::Value* zero = llvm::ConstantInt::get(type, 0);
    emit_trap_if(builder_.CreateICmpEQ(rhs, zero), diag::Code::RT0001,
                 "integer division by zero");
    if (is_unsigned_type(operand_ty)) {
        return remainder ? builder_.CreateURem(lhs, rhs)
                         : builder_.CreateUDiv(lhs, rhs);
    }
    // LLVM leaves `MIN / -1` undefined, so -1 never reaches it.
    llvm::Value* negates = builder_.CreateICmpEQ(
        rhs, llvm::Constant::getAllOnesValue(type));
    if (opts_.overflow_checks && !remainder)
        emit_overflow_trap(
            builder_.CreateAnd(negates, emit_is_least(lhs)), operand_ty, "/");
    llvm::Value* safe = builder_.CreateSelect(
        negates, llvm::ConstantInt::get(type, 1), rhs);
    if (remainder) {
        return builder_.CreateSelect(negates, zero,
                                     builder_.CreateSRem(lhs, safe));
    }
    return builder_.CreateSelect(negates, builder_.CreateNeg(lhs),
                                 builder_.CreateSDiv(lhs, safe));
}

llvm::Value* IrEmitter::emit_is_least(llvm::Value* value)
{
    llvm::Type* type = value->getType();
    return builder_.CreateICmpEQ(
        value, llvm::ConstantInt::get(type, llvm::APInt::getSignedMinValue(
                                                type->getIntegerBitWidth())));
}

llvm::Value* IrEmitter::emit_int_power(llvm::Value* base, llvm::Value* exp,
                                       TypeId operand_ty)
{
    llvm::Type* type = base->getType();
    const bool is_unsigned = is_unsigned_type(operand_ty);
    const bool checks = opts_.overflow_checks;
    llvm::Value* zero = llvm::ConstantInt::get(type, 0);
    if (!is_unsigned)
        emit_trap_if(builder_.CreateICmpSLT(exp, zero), diag::Code::RT0005,
                     "negative integer exponent");
    const std::string name =
        support::format("__slang_pow_{}{}", is_unsigned ? 'u' : 'i',
                        type->getIntegerBitWidth());
    llvm::Function* power = mod_.getFunction(name);
    if (power == nullptr) {
        // Returns the power, and whether it did not fit.
        llvm::Type* both = llvm::StructType::get(ctx_, {type, i1_ty_});
        power = emit_helper_fn(name, both, {type, type}, [&](llvm::Function* fn) {
            llvm::Value* one = llvm::ConstantInt::get(type, 1);
            const auto times = [&](llvm::Value* a, llvm::Value* b) {
                return checks ? emit_overflowing(ast::BinaryOp::Mul,
                                                 is_unsigned, a, b)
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
                builder_.CreateAnd(builder_.CreateICmpNE(rest, zero),
                                   squared.overflows));
            result->addIncoming(one, entry);
            result->addIncoming(
                builder_.CreateSelect(odd, product.value, result), body);
            square->addIncoming(fn->getArg(0), entry);
            square->addIncoming(squared.value, body);
            left->addIncoming(fn->getArg(1), entry);
            left->addIncoming(rest, body);
            lost->addIncoming(builder_.getFalse(), entry);
            lost->addIncoming(builder_.CreateOr(lost, lost_now), body);
            builder_.CreateBr(loop);
            builder_.SetInsertPoint(done);
            builder_.CreateAggregateRet(
                std::array<llvm::Value*, 2>{result, lost}.data(), 2);
        });
    }
    llvm::Value* both = builder_.CreateCall(power, {base, exp});
    if (checks)
        emit_overflow_trap(builder_.CreateExtractValue(both, 1), operand_ty,
                           "**");
    return builder_.CreateExtractValue(both, 0);
}

llvm::Value* IrEmitter::emit_option(TypeId option, llvm::Value* value,
                                    llvm::Value* is_none)
{
    const auto& type = std::get<EnumType>(hir_.types.get(option).kind);
    const auto& variants = hir_.enums[type.enum_id].variants;
    const std::uint32_t some = variants[0].name == "Some" ? 0 : 1;
    llvm::Type* ety = enum_types_[type.enum_id];
    llvm::AllocaInst* slot =
        spill(llvm::Constant::getNullValue(ety), "option");
    builder_.CreateStore(
        builder_.CreateSelect(is_none, llvm::ConstantInt::get(i32_ty_, 1 - some),
                              llvm::ConstantInt::get(i32_ty_, some)),
        builder_.CreateStructGEP(ety, slot, 0));
    store_enum_payload(slot, type.enum_id, some, 0, value);
    return builder_.CreateLoad(ety, slot);
}

namespace {

/// @brief Tells whether a number belongs to no character.
///
/// Characters are below 0x110000, and none has 0xD800 to 0xDFFF.
/// @param builder Where the comparison goes.
/// @param number Integer of any width.
/// @param is_unsigned Whether its type has no sign.
/// @return One bit, set when there is no such character.
llvm::Value* emit_is_no_char(llvm::IRBuilder<>& builder, llvm::Value* number,
                             bool is_unsigned)
{
    if (number->getType()->getIntegerBitWidth() < 32)
        number = builder.CreateIntCast(number, builder.getInt32Ty(), !is_unsigned);
    const auto same_type = [&](std::uint64_t n) {
        return llvm::ConstantInt::get(number->getType(), n);
    };
    return builder.CreateOr(
        builder.CreateICmpUGE(number, same_type(0x110000)),
        builder.CreateICmpULT(builder.CreateSub(number, same_type(0xD800)),
                              same_type(0x800)));
}

} // namespace

std::optional<llvm::Value*> IrEmitter::emit_integer_builtin(const HirCall& call,
                                                            TypeId res_ty)
{
    std::string_view name = call.callee_name;
    if (!name.starts_with("__slang_"))
        return std::nullopt;
    name.remove_prefix(std::string_view("__slang_").size());
    if (name == "trailing_zeros" || name == "leading_zeros" || name == "count_ones") {
        // Of all bits, so a zero has as many trailing zeros as its width.
        llvm::Value* a = emit_operands(call.args)[0];
        const auto id = name == "trailing_zeros" ? llvm::Intrinsic::cttz
                        : name == "leading_zeros" ? llvm::Intrinsic::ctlz
                                                  : llvm::Intrinsic::ctpop;
        if (id == llvm::Intrinsic::ctpop)
            return builder_.CreateUnaryIntrinsic(id, a);
        return builder_.CreateBinaryIntrinsic(id, a, builder_.getFalse());
    }
    if ((name == "rotl" || name == "rotr") && call.args.size() == 2) {
        const auto ops = emit_operands(call.args);
        const auto id =
            name == "rotl" ? llvm::Intrinsic::fshl : llvm::Intrinsic::fshr;
        return builder_.CreateIntrinsic(id, {ops[0]->getType()},
                                        {ops[0], ops[0], ops[1]});
    }
    const bool wraps = name.starts_with("wrapping_");
    if (!wraps && !name.starts_with("checked_"))
        return std::nullopt;
    const std::string_view op = name.substr(name.find('_') + 1);

    const TypeId type = call.args[0]->type;
    const bool is_unsigned = is_unsigned_type(type);
    const auto operands = emit_operands(call.args);
    llvm::Value* a = operands[0];
    if (op == "as") {
        // Both ways in a type that holds every value of either.
        const auto& option = std::get<EnumType>(hir_.types.get(res_ty).kind);
        const TypeId to = hir_.enums[option.enum_id].type_args[0];
        llvm::Type* target = lower_type(to);
        if (to == hir_.types.char_ty())
            return emit_option(res_ty,
                               builder_.CreateIntCast(a, target, !is_unsigned),
                               emit_is_no_char(builder_, a, is_unsigned));
        const bool to_unsigned = is_unsigned_type(to);
        llvm::Type* wide = builder_.getIntNTy(
            std::max(a->getType()->getIntegerBitWidth(),
                     target->getIntegerBitWidth()) + 1);
        llvm::Value* value = builder_.CreateIntCast(a, target, !is_unsigned);
        llvm::Value* differs = builder_.CreateICmpNE(
            builder_.CreateIntCast(a, wide, !is_unsigned),
            builder_.CreateIntCast(value, wide, !to_unsigned));
        return emit_option(res_ty, value, differs);
    }
    if (op == "div") {
        llvm::Value* b = operands[1];
        llvm::Value* bad = builder_.CreateIsNull(b);
        if (!is_unsigned)
            bad = builder_.CreateOr(
                bad, builder_.CreateAnd(
                         emit_is_least(a),
                         builder_.CreateICmpEQ(
                             b, llvm::Constant::getAllOnesValue(b->getType()))));
        llvm::Value* safe = builder_.CreateSelect(
            bad, llvm::ConstantInt::get(b->getType(), 1), b);
        return emit_option(res_ty,
                           is_unsigned ? builder_.CreateUDiv(a, safe)
                                       : builder_.CreateSDiv(a, safe),
                           bad);
    }
    // `-a` is `0 - a`.
    llvm::Value* lhs =
        op == "neg" ? llvm::Constant::getNullValue(a->getType()) : a;
    llvm::Value* rhs = op == "neg" ? a : operands[1];
    const auto kind = op == "add"   ? ast::BinaryOp::Add
                      : op == "mul" ? ast::BinaryOp::Mul
                                    : ast::BinaryOp::Sub;
    if (wraps) {
        return kind == ast::BinaryOp::Add   ? builder_.CreateAdd(lhs, rhs)
               : kind == ast::BinaryOp::Mul ? builder_.CreateMul(lhs, rhs)
                                            : builder_.CreateSub(lhs, rhs);
    }
    const auto [value, overflows] =
        emit_overflowing(kind, is_unsigned, lhs, rhs);
    return emit_option(res_ty, value, overflows);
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

    // By the types of the source: a tuple of two pointers and a number has
    // the same LLVM type as a pointer that remembers its region.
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
        if (dst_ty == hir_.types.char_ty() && sb > 1 &&
            (sb > 8 || !is_unsigned_type(src_ty))) {
            emit_trap_if(emit_is_no_char(builder_, src, is_unsigned_type(src_ty)),
                         diag::Code::RT0021, "no character has this number");
        }
        if (db == sb) return src;
        if (dst_ty == hir_.types.bool_ty())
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
        const unsigned db = ldst->getIntegerBitWidth();
        const bool is_u = is_unsigned_type(dst_ty);
        if (db <= 128) {
            // Out-of-range values become the closest integer and NaN zero.
            return builder_.CreateIntrinsic(
                is_u ? llvm::Intrinsic::fptoui_sat
                     : llvm::Intrinsic::fptosi_sat,
                {ldst, lsrc}, {src});
        }
        // LLVM 21's SelectionDAG lacks fptosi.sat/fptoui.sat libcalls above 128
        // bits. Saturate NaN and out-of-range values explicitly, then convert
        // finite in-range doubles through bigint.
        llvm::Value* f64v =
            lsrc->isDoubleTy() ? src : builder_.CreateFPExt(src, f64_ty_);
        llvm::Function* fn = builder_.GetInsertBlock()->getParent();
        auto* bb_fin = llvm::BasicBlock::Create(ctx_, "f2i.fin", fn);
        auto* bb_conv = llvm::BasicBlock::Create(ctx_, "f2i.conv", fn);
        auto* bb_done = llvm::BasicBlock::Create(ctx_, "f2i.done", fn);
        llvm::Value* zero = llvm::ConstantInt::get(ldst, 0);
        const llvm::APInt smin = llvm::APInt(db, 1).shl(db - 1);
        const llvm::APInt smax = smin - 1;
        llvm::Value* min_int =
            is_u ? zero : llvm::ConstantInt::get(ldst, smin);
        llvm::Value* max_int =
            is_u ? llvm::ConstantInt::getAllOnesValue(ldst)
                 : llvm::ConstantInt::get(ldst, smax);
        llvm::Value* is_nan = builder_.CreateFCmpUNO(f64v, f64v);
        auto* bb_entry = builder_.GetInsertBlock();
        builder_.CreateCondBr(is_nan, bb_done, bb_fin);

        builder_.SetInsertPoint(bb_fin);
        const double lo = is_u ? 0.0 : -std::ldexp(1.0, static_cast<int>(db - 1));
        const double hi = std::ldexp(1.0, static_cast<int>(is_u ? db : db - 1));
        llvm::Value* is_lo =
            builder_.CreateFCmpOLT(f64v, llvm::ConstantFP::get(f64_ty_, lo));
        llvm::Value* is_hi =
            builder_.CreateFCmpOGE(f64v, llvm::ConstantFP::get(f64_ty_, hi));
        llvm::Value* clamped = builder_.CreateSelect(is_lo, min_int, max_int);
        llvm::Value* out_of_range = builder_.CreateOr(is_lo, is_hi);
        builder_.CreateCondBr(out_of_range, bb_done, bb_conv);

        builder_.SetInsertPoint(bb_conv);
        llvm::Value* big = builder_.CreateCall(
            rt_fn("slang_rt_bigint_from_f64", ptr_ty_, {f64_ty_}), {f64v});
        llvm::Value* wide = emit_big_cast(big, hir_.types.bigint_ty(), dst_ty);
        builder_.CreateCall(rt_fn("slang_rt_bigint_drop", void_ty_, {ptr_ty_}),
                            {big});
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
