/// @file
/// @brief Implementation of IntrinsicsEmitter for LLVM bit, carry, crypto, and barrier intrinsics.

#include "intrinsics.hpp"

#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/InlineAsm.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/IntrinsicsAArch64.h>
#include <llvm/IR/IntrinsicsX86.h>

#include <cstdint>

namespace slang::codegen {

using namespace slang::hir;

llvm::Value* IntrinsicsEmitter::bitcast_vec(llvm::Value* val,
                                            llvm::Type* dst_ty)
{
    if (val->getType() == dst_ty)
        return val;
    return e_.builder_.CreateBitCast(val, dst_ty);
}

llvm::Value* IntrinsicsEmitter::emit_ct_barrier(llvm::Value* val)
{
    llvm::Type* ty = val->getType();
    if (ty->isVoidTy())
        return nullptr;
    // Scalar integers up to 64 bits and pointers pass directly through a
    // portable zero-instruction `=r,0` register barrier without spilling.
    if (ty->isIntegerTy(1)) {
        llvm::Value* ext = e_.builder_.CreateZExt(val, e_.i8_ty_);
        auto* ft = llvm::FunctionType::get(e_.i8_ty_, {e_.i8_ty_}, false);
        auto* iasm = llvm::InlineAsm::get(ft, "", "=r,0", /*hasSideEffects=*/true);
        llvm::Value* out = e_.builder_.CreateCall(iasm, {ext});
        return e_.builder_.CreateTrunc(out, e_.i1_ty_);
    }
    if ((ty->isIntegerTy() && ty->getIntegerBitWidth() <= 64U) ||
        ty->isPointerTy()) {
        auto* ft = llvm::FunctionType::get(ty, {ty}, false);
        auto* iasm = llvm::InlineAsm::get(ft, "", "=r,0", /*hasSideEffects=*/true);
        return e_.builder_.CreateCall(iasm, {val});
    }
    // Floats, SIMD vectors, >64-bit integers, and aggregates use a portable
    // memory clobber barrier on a stack slot.
    llvm::AllocaInst* slot = e_.spill(val, "ct.barrier");
    auto* ft = llvm::FunctionType::get(e_.void_ty_, {e_.ptr_ty_}, false);
    auto* iasm =
        llvm::InlineAsm::get(ft, "", "r,~{memory}", /*hasSideEffects=*/true);
    e_.builder_.CreateCall(iasm, {slot});
    return e_.builder_.CreateLoad(ty, slot);
}

llvm::Value* IntrinsicsEmitter::emit(std::string_view name,
                                     const std::vector<llvm::Value*>& args,
                                     TypeId res_ty)
{
    if ((name == "ct_barrier" || name == "black_box") && args.size() == 1)
        return emit_ct_barrier(args[0]);

    if (name == "llvm.fshl" && args.size() == 3) {
        return e_.builder_.CreateIntrinsic(llvm::Intrinsic::fshl,
                                           {args[0]->getType()}, args);
    }
    if (name == "llvm.fshr" && args.size() == 3) {
        return e_.builder_.CreateIntrinsic(llvm::Intrinsic::fshr,
                                           {args[0]->getType()}, args);
    }
    if (name == "llvm.bswap" && args.size() == 1) {
        return e_.builder_.CreateUnaryIntrinsic(llvm::Intrinsic::bswap,
                                                args[0]);
    }

    auto emit_ovf = [&](llvm::Intrinsic::ID id) -> llvm::Value* {
        llvm::Value* raw = e_.builder_.CreateBinaryIntrinsic(id, args[0], args[1]);
        llvm::Type* pair_ty = e_.lower_type(res_ty);
        llvm::Value* out = llvm::UndefValue::get(pair_ty);
        out = e_.builder_.CreateInsertValue(
            out, e_.builder_.CreateExtractValue(raw, 0), 0);
        out = e_.builder_.CreateInsertValue(
            out, e_.builder_.CreateExtractValue(raw, 1), 1);
        return out;
    };
    if (name == "llvm.uadd.with.overflow" && args.size() == 2)
        return emit_ovf(llvm::Intrinsic::uadd_with_overflow);
    if (name == "llvm.usub.with.overflow" && args.size() == 2)
        return emit_ovf(llvm::Intrinsic::usub_with_overflow);
    if (name == "llvm.sadd.with.overflow" && args.size() == 2)
        return emit_ovf(llvm::Intrinsic::sadd_with_overflow);
    if (name == "llvm.ssub.with.overflow" && args.size() == 2)
        return emit_ovf(llvm::Intrinsic::ssub_with_overflow);
    if (name == "llvm.umul.with.overflow" && args.size() == 2)
        return emit_ovf(llvm::Intrinsic::umul_with_overflow);
    if (name == "llvm.smul.with.overflow" && args.size() == 2)
        return emit_ovf(llvm::Intrinsic::smul_with_overflow);

    if ((name == "add_carry" || name == "sub_borrow") && args.size() == 3) {
        const auto id = name == "add_carry"
                            ? llvm::Intrinsic::uadd_with_overflow
                            : llvm::Intrinsic::usub_with_overflow;
        llvm::Value* step1 =
            e_.builder_.CreateBinaryIntrinsic(id, args[0], args[1]);
        llvm::Value* v1 = e_.builder_.CreateExtractValue(step1, 0);
        llvm::Value* c1 = e_.builder_.CreateExtractValue(step1, 1);
        llvm::Value* cin = e_.builder_.CreateZExt(args[2], args[0]->getType());
        llvm::Value* step2 = e_.builder_.CreateBinaryIntrinsic(id, v1, cin);
        llvm::Value* v2 = e_.builder_.CreateExtractValue(step2, 0);
        llvm::Value* c2 = e_.builder_.CreateExtractValue(step2, 1);
        llvm::Value* cout = e_.builder_.CreateOr(c1, c2);
        llvm::Type* pair_ty = e_.lower_type(res_ty);
        llvm::Value* out = llvm::UndefValue::get(pair_ty);
        out = e_.builder_.CreateInsertValue(out, v2, 0);
        out = e_.builder_.CreateInsertValue(out, cout, 1);
        return out;
    }

    if (name == "widening_mul" && args.size() == 2) {
        llvm::Type* elem_ty = args[0]->getType();
        const unsigned bits = elem_ty->getIntegerBitWidth();
        llvm::Type* wide_ty = llvm::IntegerType::get(e_.ctx_, bits * 2U);
        llvm::Value* wa = e_.builder_.CreateZExt(args[0], wide_ty);
        llvm::Value* wb = e_.builder_.CreateZExt(args[1], wide_ty);
        llvm::Value* prod = e_.builder_.CreateMul(wa, wb);
        llvm::Value* lo = e_.builder_.CreateTrunc(prod, elem_ty);
        llvm::Value* hi = e_.builder_.CreateTrunc(
            e_.builder_.CreateLShr(prod, bits), elem_ty);
        llvm::Type* pair_ty = e_.lower_type(res_ty);
        llvm::Value* out = llvm::UndefValue::get(pair_ty);
        out = e_.builder_.CreateInsertValue(out, lo, 0);
        out = e_.builder_.CreateInsertValue(out, hi, 1);
        return out;
    }

    llvm::Type* ret_ty = e_.lower_type(res_ty);
    auto* v2i64 = llvm::FixedVectorType::get(e_.i64_ty_, 2);
    auto* v16i8 = llvm::FixedVectorType::get(e_.i8_ty_, 16);

    auto emit_x86_aes2 = [&](llvm::Intrinsic::ID id) -> llvm::Value* {
        llvm::Function* fn = llvm::Intrinsic::getOrInsertDeclaration(&e_.mod_, id);
        llvm::Value* res = e_.builder_.CreateCall(
            fn, {bitcast_vec(args[0], v2i64), bitcast_vec(args[1], v2i64)});
        return bitcast_vec(res, ret_ty);
    };
    if (name == "llvm.x86.aesni.aesenc" && args.size() == 2)
        return emit_x86_aes2(llvm::Intrinsic::x86_aesni_aesenc);
    if (name == "llvm.x86.aesni.aesenclast" && args.size() == 2)
        return emit_x86_aes2(llvm::Intrinsic::x86_aesni_aesenclast);
    if (name == "llvm.x86.aesni.aesdec" && args.size() == 2)
        return emit_x86_aes2(llvm::Intrinsic::x86_aesni_aesdec);
    if (name == "llvm.x86.aesni.aesdeclast" && args.size() == 2)
        return emit_x86_aes2(llvm::Intrinsic::x86_aesni_aesdeclast);
    if (name == "llvm.x86.aesni.aesimc" && args.size() == 1) {
        llvm::Function* fn = llvm::Intrinsic::getOrInsertDeclaration(
            &e_.mod_, llvm::Intrinsic::x86_aesni_aesimc);
        return bitcast_vec(
            e_.builder_.CreateCall(fn, {bitcast_vec(args[0], v2i64)}), ret_ty);
    }
    if (name == "llvm.x86.aesni.aeskeygenassist" && args.size() == 2) {
        llvm::Function* fn = llvm::Intrinsic::getOrInsertDeclaration(
            &e_.mod_, llvm::Intrinsic::x86_aesni_aeskeygenassist);
        return bitcast_vec(
            e_.builder_.CreateCall(fn, {bitcast_vec(args[0], v2i64), args[1]}),
            ret_ty);
    }
    if (name == "llvm.x86.pclmulqdq" && args.size() == 3) {
        llvm::Function* fn = llvm::Intrinsic::getOrInsertDeclaration(
            &e_.mod_, llvm::Intrinsic::x86_pclmulqdq);
        return bitcast_vec(
            e_.builder_.CreateCall(fn, {bitcast_vec(args[0], v2i64),
                                        bitcast_vec(args[1], v2i64), args[2]}),
            ret_ty);
    }

    auto emit_arm_aes2 = [&](llvm::Intrinsic::ID id) -> llvm::Value* {
        llvm::Function* fn = llvm::Intrinsic::getOrInsertDeclaration(&e_.mod_, id);
        llvm::Value* res = e_.builder_.CreateCall(
            fn, {bitcast_vec(args[0], v16i8), bitcast_vec(args[1], v16i8)});
        return bitcast_vec(res, ret_ty);
    };
    if (name == "llvm.aarch64.crypto.aese" && args.size() == 2)
        return emit_arm_aes2(llvm::Intrinsic::aarch64_crypto_aese);
    if (name == "llvm.aarch64.crypto.aesd" && args.size() == 2)
        return emit_arm_aes2(llvm::Intrinsic::aarch64_crypto_aesd);
    if (name == "llvm.aarch64.crypto.aesmc" && args.size() == 1) {
        llvm::Function* fn = llvm::Intrinsic::getOrInsertDeclaration(
            &e_.mod_, llvm::Intrinsic::aarch64_crypto_aesmc);
        return bitcast_vec(
            e_.builder_.CreateCall(fn, {bitcast_vec(args[0], v16i8)}), ret_ty);
    }
    if (name == "llvm.aarch64.crypto.aesimc" && args.size() == 1) {
        llvm::Function* fn = llvm::Intrinsic::getOrInsertDeclaration(
            &e_.mod_, llvm::Intrinsic::aarch64_crypto_aesimc);
        return bitcast_vec(
            e_.builder_.CreateCall(fn, {bitcast_vec(args[0], v16i8)}), ret_ty);
    }
    if (name == "llvm.aarch64.neon.pmull64" && args.size() == 2) {
        llvm::Function* fn = llvm::Intrinsic::getOrInsertDeclaration(
            &e_.mod_, llvm::Intrinsic::aarch64_neon_pmull64);
        return bitcast_vec(e_.builder_.CreateCall(fn, {args[0], args[1]}),
                           ret_ty);
    }

    return nullptr;
}

} // namespace slang::codegen
