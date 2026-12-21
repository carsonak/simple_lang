/// @file
/// @brief LLVM IR lowering for portable SIMD vector operations (`Simd![T, N]`).

#ifndef SLANG_LIB_CODEGEN_SIMD_HPP
#define SLANG_LIB_CODEGEN_SIMD_HPP

#include "ir_emitter_impl.hpp"

#include <optional>

namespace slang::codegen {

/// @brief Emits LLVM vector instructions (`<N x T>`) for `Simd![T, N]` builtins and operators.
class SimdEmitter {
public:
    /// @brief Constructs a SIMD emitter bound to @p emitter.
    /// @param emitter Owning IR emitter.
    explicit SimdEmitter(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Lowers `__slang_simd_*` built-in calls (`splat`, `load`, `store`,
    ///        `get`, `set`, `shuffle`, `wrapping_*`, `reduce_*`, `any`, `all`).
    /// @param call HIR call expression.
    /// @param res_ty Resolved result TypeId.
    /// @return Emitted value (`nullptr` for void calls), or `std::nullopt` if not a SIMD call.
    [[nodiscard]] std::optional<llvm::Value*> emit_builtin(const HirCall& call,
                                                           TypeId res_ty);

    /// @brief Lowers unary `-` and `~` on a `Simd![T, N]` value.
    /// @param op Unary operator.
    /// @param type Operand `SimdType` TypeId.
    /// @param val Lowered vector value (`<N x T>`).
    /// @return Resulting vector value.
    [[nodiscard]] llvm::Value* emit_unary(ast::UnaryOp op, TypeId type,
                                          llvm::Value* val);

    /// @brief Lowers binary arithmetic, bitwise, shift, and equality operators on `Simd![T, N]`.
    /// @param op Binary operator.
    /// @param type Operand `SimdType` TypeId.
    /// @param lhs Lowered left vector operand.
    /// @param rhs Lowered right vector operand.
    /// @return Resulting vector value (or `i1` for `==` / `!=`).
    [[nodiscard]] llvm::Value* emit_binary(ast::BinaryOp op, TypeId type,
                                           llvm::Value* lhs, llvm::Value* rhs);

private:
    /// @brief Emits checked or wrapping integer vector `+`, `-`, `*`.
    /// @param op Arithmetic operator (`Add`, `Sub`, `Mul`).
    /// @param type `SimdType` TypeId.
    /// @param is_unsigned Whether lane elements are unsigned.
    /// @param lhs Left vector operand.
    /// @param rhs Right vector operand.
    /// @param symbol Operator spelling for overflow trap diagnostics.
    /// @return Resulting `<N x iW>` vector.
    llvm::Value* emit_int_arith(ast::BinaryOp op, TypeId type, bool is_unsigned,
                                llvm::Value* lhs, llvm::Value* rhs,
                                std::string_view symbol);

    /// @brief Emits bounds-checked vector integer division (`RT0001` / `RT0016`).
    /// @param type `SimdType` TypeId.
    /// @param is_unsigned Whether lane elements are unsigned.
    /// @param lhs Dividend vector.
    /// @param rhs Divisor vector.
    /// @return Quotient vector.
    llvm::Value* emit_int_div(TypeId type, bool is_unsigned, llvm::Value* lhs,
                              llvm::Value* rhs);

    /// @brief Emits safe lane-wise shift clamping out-of-range shift counts.
    /// @param lhs Value vector.
    /// @param rhs Shift-count vector.
    /// @param right `true` for right shift, `false` for left shift.
    /// @param is_unsigned Whether lane elements are unsigned.
    /// @return Shifted vector.
    llvm::Value* emit_shift(llvm::Value* lhs, llvm::Value* rhs, bool right,
                            bool is_unsigned);

    /// @brief Emits overflow-safe slice bounds check for `load`/`store` (`RT0010`).
    /// @param len Slice length (`i64`).
    /// @param at Start index (`i64`).
    /// @param lanes Number of lanes to access.
    void emit_slice_bounds_check(llvm::Value* len, llvm::Value* at,
                                 std::uint32_t lanes);

    IrEmitter& e_; ///< Owning IR emitter.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_SIMD_HPP
