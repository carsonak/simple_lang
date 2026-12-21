/// @file
/// @brief Structural equality and ordering emission.

#ifndef SLANG_LIB_CODEGEN_COMPARISON_HPP
#define SLANG_LIB_CODEGEN_COMPARISON_HPP

#include "emitter_state.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Value.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::codegen {

class IrEmitter;

/// @brief Structural equality and ordering emission.
class Comparison {
public:
    /// @brief Constructs the emitter part.
    /// @param emitter Owning IR emitter.
    explicit Comparison(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Compares values part by part, or gives an `Ordering`.
    /// @param b The comparison.
    /// @param res_ty `bool` or `Ordering`.
    /// @return Emitted value or status.
    llvm::Value* emit_comparison(const HirBinary& b, TypeId res_ty);

    /// @brief Compares two values in memory.
    /// @param is_order Whether the result says which one is less.
    /// @param align How the values are aligned; by default as their type asks.
    /// @return `i32`: 0 when they are equal, and negative when the first is less.
    ///         Without @p is_order any other number stands for different.
    /// @param type Input parameter.
    /// @param a Input parameter.
    /// @param b Input parameter.
    llvm::Value* emit_compare_at(TypeId type, llvm::Value* a, llvm::Value* b,
                                 bool is_order, llvm::MaybeAlign align = {});

    /// @brief Returns whether values of @p type are compared through their
    ///        addresses, part by part.
    /// @param type Input parameter.
    /// @return Emitted value or status.
    [[nodiscard]] bool is_compared_by_parts(TypeId type) const;

    /// @brief Like emit_compare_at(), for loaded values without parts.
    /// @param type Input parameter.
    /// @param a Input parameter.
    /// @param b Input parameter.
    /// @param is_order Input parameter.
    /// @return Emitted value or status.
    llvm::Value* emit_compare_values(TypeId type, llvm::Value* a, llvm::Value* b,
                                     bool is_order);

    /// @brief Calls an operator that the language uses by itself.
    /// @param type Any type.
    /// @param name Such as `op ==`.
    /// @param args Arguments of the method.
    /// @return Its result, or nothing when @p type has no such method.
    std::optional<llvm::Value*> emit_operator(TypeId type, std::string_view name,
                                              std::vector<llvm::Value*> args);

    /// @brief Finds what stands for a value in comparisons and hashes.
    /// @param type Type of the values; becomes that of what `op borrow` returns.
    /// @param places Their addresses; likewise.
    void emit_borrowed_forms(TypeId& type, std::vector<llvm::Value*>& places);

    /// @brief Compares the parts of two values in turn, up to the first difference.
    /// @param type Input parameter.
    /// @param a Input parameter.
    /// @param b Input parameter.
    /// @param is_order Input parameter.
    void emit_compare_parts(TypeId type, llvm::Value* a, llvm::Value* b,
                            bool is_order);

    /// @brief Goes through the parts of one value, or of several values of one type.
    ///
    /// Emits into the current function, which `part` and `count` may leave.
    /// @param type Type that is_compared_by_parts().
    /// @param places Addresses of the values.
    /// @param visit What to do with the parts.
    void emit_each_part(TypeId type, const std::vector<llvm::Value*>& places,
                        const PartVisitor& visit);

    /// @brief Goes through the elements of sequences of equal length.
    /// @param elem Type of an element.
    /// @param data Address of the first one, for each sequence.
    /// @param count Number of elements, an `i64`.
    /// @param visit Input parameter.
    void emit_each_element(TypeId elem, const std::vector<llvm::Value*>& data,
                           llvm::Value* count, const PartVisitor& visit);

    /// @brief Returns from a comparison when @p order is not 0.
    /// @param order Input parameter.
    void emit_return_difference(llvm::Value* order);


private:
    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_COMPARISON_HPP
