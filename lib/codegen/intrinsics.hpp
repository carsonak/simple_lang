/// @file
/// @brief LLVM IR lowering for `@[intrinsic("...")]` bit, carry, crypto, and barrier intrinsics.

#ifndef SLANG_LIB_CODEGEN_INTRINSICS_HPP
#define SLANG_LIB_CODEGEN_INTRINSICS_HPP

#include "ir_emitter_impl.hpp"

#include <string_view>
#include <vector>

namespace slang::codegen {

/// @brief Emits LLVM IR intrinsics and inline-asm barriers for `@[intrinsic("...")]` calls.
class IntrinsicsEmitter {
public:
    /// @brief Constructs an intrinsics emitter bound to @p emitter.
    /// @param emitter Owning IR emitter.
    explicit IntrinsicsEmitter(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Lowers an `@[intrinsic(name)]` call to LLVM IR.
    /// @param name Intrinsic identifier (e.g. `"llvm.bswap"`, `"llvm.x86.aesni.aesenc"`, `"ct_barrier"`).
    /// @param args Lowered call arguments.
    /// @param res_ty Resolved HIR result TypeId.
    /// @return Emitted LLVM value, or `nullptr` if not handled.
    [[nodiscard]] llvm::Value* emit(std::string_view name,
                                    const std::vector<llvm::Value*>& args,
                                    TypeId res_ty);

private:
    /// @brief Bitcasts @p val to @p dst_ty when their LLVM types differ.
    /// @param val Source value.
    /// @param dst_ty Destination LLVM vector type of equal bit width.
    /// @return Bitcast value, or @p val unchanged if types already match.
    llvm::Value* bitcast_vec(llvm::Value* val, llvm::Type* dst_ty);

    /// @brief Emits an inline-asm constant-time optimization barrier (`ct_barrier` / `black_box`).
    /// @param val Input value.
    /// @return Opaque barriered value of the same LLVM type.
    llvm::Value* emit_ct_barrier(llvm::Value* val);

    IrEmitter& e_; ///< Owning IR emitter.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_INTRINSICS_HPP
