/// @file
/// @brief Structural hash-function emission.

#ifndef SLANG_LIB_CODEGEN_HASHING_HPP
#define SLANG_LIB_CODEGEN_HASHING_HPP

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

/// @brief Structural hash-function emission.
class Hashing {
public:
    /// @brief Constructs the emitter part.
    /// @param emitter Owning IR emitter.
    explicit Hashing(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Adds the value at an address to a `std.core.Hasher`.
    /// @param type Input parameter.
    /// @param place Input parameter.
    /// @param hasher Input parameter.
    /// @param align Input parameter.
    void emit_hash_at(TypeId type, llvm::Value* place, llvm::Value* hasher,
                      llvm::MaybeAlign align = {});

    /// @brief Adds a number, which is zero-extended, to a `Hasher`.
    /// @param word Input parameter.
    /// @param hasher Input parameter.
    void emit_hash_word(llvm::Value* word, llvm::Value* hasher);

    /// @brief Emits one of the functions of `std.core` that look at a key as a
    ///        lookup does, see `core.Lent`.
    /// @param call Input parameter.
    /// @param name Input parameter.
    /// @param args Input parameter.
    /// @param res_ty Input parameter.
    /// @return Emitted value or status.
    llvm::Value* emit_key_call(const HirCall& call, std::string_view name,
                               const std::vector<llvm::Value*>& args,
                               TypeId res_ty);


private:
    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_HASHING_HPP
