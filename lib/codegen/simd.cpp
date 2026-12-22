/// @file
/// @brief Implementation of SimdEmitter for `<N x T>` vector IR lowering.

#include "simd.hpp"

#include "slang/diag/codes.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Intrinsics.h>

#include <cstdint>
#include <string_view>
#include <variant>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

void SimdEmitter::emit_slice_bounds_check(llvm::Value* len, llvm::Value* at,
                                          std::uint32_t lanes)
{
    // Overflow-safe check: `at > len || (len - at) < lanes`.
    llvm::Value* past_end = e_.builder_.CreateICmpUGT(at, len);
    llvm::Value* rem = e_.builder_.CreateSub(len, at);
    llvm::Value* too_short = e_.builder_.CreateICmpULT(
        rem, llvm::ConstantInt::get(e_.i64_ty_, lanes));
    e_.emit_trap_if(e_.builder_.CreateOr(past_end, too_short),
                    diag::Code::RT0010,
                    "Simd slice access index out of range");
}

std::optional<llvm::Value*> SimdEmitter::emit_builtin(const HirCall& call,
                                                      TypeId res_ty)
{
    std::string_view name = call.callee_name;
    if (!name.starts_with("__slang_simd_"))
        return std::nullopt;
    name.remove_prefix(std::string_view("__slang_simd_").size());

    if (name == "splat" && call.args.size() == 1) {
        const auto& sv = std::get<SimdType>(e_.hir_.types.get(res_ty).kind);
        llvm::Value* v = e_.emit_borrow(call.args[0].get());
        return e_.builder_.CreateVectorSplat(sv.lanes, v);
    }

    if (name == "load" && call.args.size() == 2) {
        const auto& sv = std::get<SimdType>(e_.hir_.types.get(res_ty).kind);
        const auto ops = e_.emit_operands(call.args);
        llvm::Value* ptr = e_.builder_.CreateExtractValue(ops[0], 0);
        llvm::Value* len = e_.builder_.CreateExtractValue(ops[0], 1);
        llvm::Value* at = e_.coerce_to_i64(ops[1], call.args[1]->type);
        emit_slice_bounds_check(len, at, sv.lanes);
        llvm::Type* elem_ty = e_.lower_type(sv.elem);
        llvm::Type* vec_ty = e_.lower_type(res_ty);
        llvm::Value* addr = e_.builder_.CreateGEP(elem_ty, ptr, at);
        // Slice storage is only guaranteed element-aligned, never vector-aligned.
        return e_.builder_.CreateAlignedLoad(
            vec_ty, addr, e_.mod_.getDataLayout().getABITypeAlign(elem_ty));
    }

    if (name == "store" && call.args.size() == 3) {
        const auto& sv =
            std::get<SimdType>(e_.hir_.types.get(call.args[0]->type).kind);
        const auto ops = e_.emit_operands(call.args);
        llvm::Value* vec = ops[0];
        llvm::Value* ptr = e_.builder_.CreateExtractValue(ops[1], 0);
        llvm::Value* len = e_.builder_.CreateExtractValue(ops[1], 1);
        llvm::Value* at = e_.coerce_to_i64(ops[2], call.args[2]->type);
        emit_slice_bounds_check(len, at, sv.lanes);
        llvm::Type* elem_ty = e_.lower_type(sv.elem);
        llvm::Value* addr = e_.builder_.CreateGEP(elem_ty, ptr, at);
        e_.builder_.CreateAlignedStore(
            vec, addr, e_.mod_.getDataLayout().getABITypeAlign(elem_ty));
        return nullptr;
    }

    if (name == "len" && call.args.size() == 1) {
        const auto& sv =
            std::get<SimdType>(e_.hir_.types.get(call.args[0]->type).kind);
        (void)e_.emit_borrow(call.args[0].get());
        return llvm::ConstantInt::get(e_.i64_ty_, sv.lanes);
    }

    if (name == "get" && call.args.size() == 2) {
        const auto& sv =
            std::get<SimdType>(e_.hir_.types.get(call.args[0]->type).kind);
        const auto ops = e_.emit_operands(call.args);
        llvm::Value* idx = e_.coerce_to_i64(ops[1], call.args[1]->type);
        e_.emit_trap_if(
            e_.builder_.CreateICmpUGE(
                idx, llvm::ConstantInt::get(e_.i64_ty_, sv.lanes)),
            diag::Code::RT0010, "Simd lane index out of range");
        return e_.builder_.CreateExtractElement(ops[0], idx);
    }

    if (name == "set" && call.args.size() == 3) {
        const auto& sv =
            std::get<SimdType>(e_.hir_.types.get(call.args[0]->type).kind);
        const auto ops = e_.emit_operands(call.args);
        llvm::Value* idx = e_.coerce_to_i64(ops[1], call.args[1]->type);
        e_.emit_trap_if(
            e_.builder_.CreateICmpUGE(
                idx, llvm::ConstantInt::get(e_.i64_ty_, sv.lanes)),
            diag::Code::RT0010, "Simd lane index out of range");
        return e_.builder_.CreateInsertElement(ops[0], ops[2], idx);
    }

    if (name == "from_array" && call.args.size() == 1) {
        const auto& sv = std::get<SimdType>(e_.hir_.types.get(res_ty).kind);
        llvm::Value* arr = e_.emit_borrow(call.args[0].get());
        llvm::AllocaInst* slot = e_.spill(arr, "simd.from_arr");
        llvm::Type* elem_ty = e_.lower_type(sv.elem);
        return e_.builder_.CreateAlignedLoad(
            e_.lower_type(res_ty), slot,
            e_.mod_.getDataLayout().getABITypeAlign(elem_ty));
    }

    if (name == "to_array" && call.args.size() == 1) {
        const auto& sv =
            std::get<SimdType>(e_.hir_.types.get(call.args[0]->type).kind);
        llvm::Value* vec = e_.emit_borrow(call.args[0].get());
        llvm::AllocaInst* slot = e_.spill(vec, "simd.to_arr");
        llvm::Type* elem_ty = e_.lower_type(sv.elem);
        return e_.builder_.CreateAlignedLoad(
            e_.lower_type(res_ty), slot,
            e_.mod_.getDataLayout().getABITypeAlign(elem_ty));
    }

    if (name == "shuffle" && call.args.size() >= 4) {
        llvm::Value* a = e_.emit_borrow(call.args[0].get());
        llvm::Value* b = e_.emit_borrow(call.args[1].get());
        std::vector<int> mask;
        mask.reserve(call.args.size() - 2);
        for (std::size_t i = 2; i < call.args.size(); ++i) {
            const auto& lit = std::get<HirIntLit>(call.args[i]->kind);
            mask.push_back(static_cast<int>(lit.value.to_i64().value_or(0)));
        }
        return e_.builder_.CreateShuffleVector(a, b, mask);
    }

    if (name == "wrapping_add" && call.args.size() == 2) {
        const auto ops = e_.emit_operands(call.args);
        return e_.builder_.CreateAdd(ops[0], ops[1]);
    }
    if (name == "wrapping_sub" && call.args.size() == 2) {
        const auto ops = e_.emit_operands(call.args);
        return e_.builder_.CreateSub(ops[0], ops[1]);
    }
    if (name == "wrapping_mul" && call.args.size() == 2) {
        const auto ops = e_.emit_operands(call.args);
        return e_.builder_.CreateMul(ops[0], ops[1]);
    }
    if (name == "wrapping_neg" && call.args.size() == 1) {
        llvm::Value* v = e_.emit_borrow(call.args[0].get());
        return e_.builder_.CreateSub(llvm::Constant::getNullValue(v->getType()),
                                     v);
    }

    if (name == "reduce_add" && call.args.size() == 1) {
        const auto& sv =
            std::get<SimdType>(e_.hir_.types.get(call.args[0]->type).kind);
        llvm::Value* v = e_.emit_borrow(call.args[0].get());
        if (e_.is_float_type(sv.elem)) {
            return e_.builder_.CreateFAddReduce(
                llvm::ConstantFP::getNegativeZero(e_.lower_type(sv.elem)), v);
        }
        return e_.builder_.CreateAddReduce(v);
    }
    if (name == "reduce_or" && call.args.size() == 1)
        return e_.builder_.CreateOrReduce(e_.emit_borrow(call.args[0].get()));
    if (name == "reduce_and" && call.args.size() == 1)
        return e_.builder_.CreateAndReduce(e_.emit_borrow(call.args[0].get()));
    if (name == "reduce_xor" && call.args.size() == 1)
        return e_.builder_.CreateXorReduce(e_.emit_borrow(call.args[0].get()));

    if ((name == "any" || name == "all") && call.args.size() == 1) {
        const auto& sv =
            std::get<SimdType>(e_.hir_.types.get(call.args[0]->type).kind);
        llvm::Value* v = e_.emit_borrow(call.args[0].get());
        llvm::Value* zero = llvm::Constant::getNullValue(v->getType());
        llvm::Value* nonzero = e_.is_float_type(sv.elem)
                                   ? e_.builder_.CreateFCmpUNE(v, zero)
                                   : e_.builder_.CreateICmpNE(v, zero);
        return name == "any" ? e_.builder_.CreateOrReduce(nonzero)
                             : e_.builder_.CreateAndReduce(nonzero);
    }

    return std::nullopt;
}

llvm::Value* SimdEmitter::emit_unary(ast::UnaryOp op, TypeId type,
                                     llvm::Value* val)
{
    const auto& sv = std::get<SimdType>(e_.hir_.types.get(type).kind);
    if (op == ast::UnaryOp::BitNot)
        return e_.builder_.CreateNot(val);
    if (op == ast::UnaryOp::Neg) {
        if (e_.is_float_type(sv.elem))
            return e_.builder_.CreateFNeg(val);
        return emit_int_arith(ast::BinaryOp::Sub, type,
                              e_.is_unsigned_type(sv.elem),
                              llvm::Constant::getNullValue(val->getType()), val,
                              "-");
    }
    return val;
}

llvm::Value* SimdEmitter::emit_int_arith(ast::BinaryOp op, TypeId type,
                                         bool is_unsigned, llvm::Value* lhs,
                                         llvm::Value* rhs,
                                         std::string_view symbol)
{
    if (e_.opts_.overflow_checks) {
        const auto [value, overflows] =
            e_.emit_overflowing(op, is_unsigned, lhs, rhs);
        llvm::Value* any_ovf = e_.builder_.CreateOrReduce(overflows);
        e_.emit_overflow_trap(any_ovf, type, symbol);
        return value;
    }
    switch (op) {
    case ast::BinaryOp::Add: return e_.builder_.CreateAdd(lhs, rhs);
    case ast::BinaryOp::Sub: return e_.builder_.CreateSub(lhs, rhs);
    default: return e_.builder_.CreateMul(lhs, rhs);
    }
}

llvm::Value* SimdEmitter::emit_int_div(TypeId type, bool is_unsigned,
                                       llvm::Value* lhs, llvm::Value* rhs)
{
    llvm::Type* vec_ty = rhs->getType();
    llvm::Value* zero = llvm::Constant::getNullValue(vec_ty);
    llvm::Value* any_zero =
        e_.builder_.CreateOrReduce(e_.builder_.CreateICmpEQ(rhs, zero));
    e_.emit_trap_if(any_zero, diag::Code::RT0001, "integer division by zero");
    if (is_unsigned)
        return e_.builder_.CreateUDiv(lhs, rhs);

    const auto& sv = std::get<SimdType>(e_.hir_.types.get(type).kind);
    const unsigned bits = e_.lower_type(sv.elem)->getIntegerBitWidth();
    llvm::Value* neg_ones = llvm::Constant::getAllOnesValue(vec_ty);
    llvm::Value* negates = e_.builder_.CreateICmpEQ(rhs, neg_ones);
    llvm::Value* min_val = llvm::ConstantVector::getSplat(
        llvm::ElementCount::getFixed(sv.lanes),
        llvm::ConstantInt::get(e_.lower_type(sv.elem),
                               llvm::APInt::getSignedMinValue(bits)));
    llvm::Value* is_min = e_.builder_.CreateICmpEQ(lhs, min_val);
    if (e_.opts_.overflow_checks) {
        llvm::Value* ovf =
            e_.builder_.CreateOrReduce(e_.builder_.CreateAnd(negates, is_min));
        e_.emit_overflow_trap(ovf, type, "/");
    }
    llvm::Value* ones = llvm::ConstantVector::getSplat(
        llvm::ElementCount::getFixed(sv.lanes),
        llvm::ConstantInt::get(e_.lower_type(sv.elem), 1));
    llvm::Value* safe = e_.builder_.CreateSelect(negates, ones, rhs);
    llvm::Value* quot = e_.builder_.CreateSDiv(lhs, safe);
    return e_.builder_.CreateSelect(negates, e_.builder_.CreateNeg(lhs), quot);
}

llvm::Value* SimdEmitter::emit_shift(llvm::Value* lhs, llvm::Value* rhs,
                                     bool right, bool is_unsigned)
{
    auto* vec_ty = llvm::cast<llvm::FixedVectorType>(lhs->getType());
    llvm::Type* elem_ty = vec_ty->getElementType();
    const unsigned bits = elem_ty->getIntegerBitWidth();
    const auto count = vec_ty->getElementCount();
    llvm::Value* bits_vec = llvm::ConstantVector::getSplat(
        count, llvm::ConstantInt::get(elem_ty, bits));
    llvm::Value* zero = llvm::Constant::getNullValue(vec_ty);
    llvm::Value* out = e_.builder_.CreateICmpUGE(rhs, bits_vec);
    if (right && !is_unsigned) {
        llvm::Value* max_sh = llvm::ConstantVector::getSplat(
            count, llvm::ConstantInt::get(elem_ty, bits - 1));
        llvm::Value* amount = e_.builder_.CreateSelect(out, max_sh, rhs);
        return e_.builder_.CreateAShr(lhs, amount);
    }
    llvm::Value* amount = e_.builder_.CreateSelect(out, zero, rhs);
    llvm::Value* shifted = right ? e_.builder_.CreateLShr(lhs, amount)
                                 : e_.builder_.CreateShl(lhs, amount);
    return e_.builder_.CreateSelect(out, zero, shifted);
}

llvm::Value* SimdEmitter::emit_binary(ast::BinaryOp op, TypeId type,
                                      llvm::Value* lhs, llvm::Value* rhs)
{
    const auto& sv = std::get<SimdType>(e_.hir_.types.get(type).kind);
    if (e_.is_float_type(sv.elem)) {
        switch (op) {
        case ast::BinaryOp::Add: return e_.builder_.CreateFAdd(lhs, rhs);
        case ast::BinaryOp::Sub: return e_.builder_.CreateFSub(lhs, rhs);
        case ast::BinaryOp::Mul: return e_.builder_.CreateFMul(lhs, rhs);
        case ast::BinaryOp::Div: return e_.builder_.CreateFDiv(lhs, rhs);
        case ast::BinaryOp::Eq:
            return e_.builder_.CreateAndReduce(
                e_.builder_.CreateFCmpOEQ(lhs, rhs));
        case ast::BinaryOp::Ne:
            return e_.builder_.CreateOrReduce(
                e_.builder_.CreateFCmpUNE(lhs, rhs));
        default: return lhs;
        }
    }

    const bool is_u = e_.is_unsigned_type(sv.elem);
    switch (op) {
    case ast::BinaryOp::Add:
        return emit_int_arith(op, type, is_u, lhs, rhs, "+");
    case ast::BinaryOp::Sub:
        return emit_int_arith(op, type, is_u, lhs, rhs, "-");
    case ast::BinaryOp::Mul:
        return emit_int_arith(op, type, is_u, lhs, rhs, "*");
    case ast::BinaryOp::Div:
        return emit_int_div(type, is_u, lhs, rhs);
    case ast::BinaryOp::BitAnd: return e_.builder_.CreateAnd(lhs, rhs);
    case ast::BinaryOp::BitOr: return e_.builder_.CreateOr(lhs, rhs);
    case ast::BinaryOp::BitXor: return e_.builder_.CreateXor(lhs, rhs);
    case ast::BinaryOp::Shl: return emit_shift(lhs, rhs, false, is_u);
    case ast::BinaryOp::Shr: return emit_shift(lhs, rhs, true, is_u);
    case ast::BinaryOp::Eq:
        return e_.builder_.CreateAndReduce(
            e_.builder_.CreateICmpEQ(lhs, rhs));
    case ast::BinaryOp::Ne:
        return e_.builder_.CreateOrReduce(
            e_.builder_.CreateICmpNE(lhs, rhs));
    default: return lhs;
    }
}

} // namespace slang::codegen
