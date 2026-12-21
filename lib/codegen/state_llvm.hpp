/// @file
/// @brief Core LLVM context, module, builder, and cached primitive LLVM types.

#ifndef SLANG_LIB_CODEGEN_STATE_LLVM_HPP
#define SLANG_LIB_CODEGEN_STATE_LLVM_HPP

#include "slang/codegen/ir_emitter.hpp"
#include "slang/hir/fwd.hpp"

#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <string>

namespace slang::codegen {

using namespace slang::hir;

/// @brief LLVM context, target module, IR builder, and fixed primitive types.
struct LlvmState {
    /// @brief Initializes core LLVM state for module emission.
    /// @param ctx LLVM context that owns the types.
    /// @param mod Module that receives the IR.
    /// @param hir Checked module to lower.
    /// @param opts Emission options.
    LlvmState(llvm::LLVMContext& ctx, llvm::Module& mod, const HirModule& hir,
              const EmitOptions& opts)
        : ctx_(ctx), mod_(mod), hir_(hir), opts_(opts), builder_(ctx)
    {
    }

    /// Owns the types.
    llvm::LLVMContext& ctx_;
    /// Receives the IR.
    llvm::Module& mod_;
    /// What is lowered.
    const HirModule& hir_;
    /// How to lower it.
    const EmitOptions& opts_;
    /// Where code is emitted.
    llvm::IRBuilder<> builder_;
    /// `ptr`.
    llvm::PointerType* ptr_ty_ = nullptr;
    /// `i1`.
    llvm::IntegerType* i1_ty_ = nullptr;
    /// `i8`.
    llvm::IntegerType* i8_ty_ = nullptr;
    /// `i32`.
    llvm::IntegerType* i32_ty_ = nullptr;
    /// `i64`.
    llvm::IntegerType* i64_ty_ = nullptr;
    /// `float`.
    llvm::Type* f32_ty_ = nullptr;
    /// `double`.
    llvm::Type* f64_ty_ = nullptr;
    /// `void`.
    llvm::Type* void_ty_ = nullptr;
    /// Text or slice: address and length.
    llvm::StructType* str_ty_ = nullptr;
    /// Pointer into a region.
    llvm::StructType* fat_ptr_ty_ = nullptr;
    /// Function and what it captured.
    llvm::StructType* closure_ty_ = nullptr;
    /// Type and value of an `Any`.
    llvm::StructType* any_ty_ = nullptr;
    /// First failure, or empty.
    std::string internal_error_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_STATE_LLVM_HPP
