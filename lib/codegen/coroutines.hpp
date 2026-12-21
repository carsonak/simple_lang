/// @file
/// @brief Coroutine spawn, await, channel, and select emission.

#ifndef SLANG_LIB_CODEGEN_COROUTINES_HPP
#define SLANG_LIB_CODEGEN_COROUTINES_HPP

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

/// @brief Coroutine spawn, await, channel, and select emission.
class Coroutines {
public:
    /// @brief Constructs the emitter part.
    /// @param emitter Owning IR emitter.
    explicit Coroutines(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Emits a stackless LLVM `llvm.coro.*` dual entry (`name$coro`) for suspending functions
    ///        so `CoroSplitPass` splits it into a resumable coroutine state machine.
    /// @param fn Input parameter.
    void emit_coro_dual_entry(const HirFunction& fn);

    /// @brief Starts a call as a coroutine.
    /// @param call Call of a named function or a function value.
    /// @param ret Type of its result.
    /// @return Task handle.
    llvm::Value* emit_coro_spawn(const HirCall& call, TypeId ret);

    /// @brief Returns the destructor for the arguments of a spawned call that
    ///        was cancelled before it started.
    /// @param call Input parameter.
    /// @param env_ty Input parameter.
    /// @param thunk_name Input parameter.
    /// @return Emitted value or status.
    llvm::Value* spawn_env_dtor(const HirCall& call, llvm::StructType* env_ty,
                                const std::string& thunk_name);

    /// @brief Awaits @p task and returns its result as type @p id.
    /// @param task Input parameter.
    /// @param id Input parameter.
    /// @return Emitted value or status.
    llvm::Value* emit_task_wait(llvm::Value* task, TypeId id);

    /// @brief `emit_select`.
    /// @param hs Input parameter.
    /// @param res_ty Input parameter.
    /// @return Emitted value or status.
    llvm::Value* emit_select(const HirSelect& hs, TypeId res_ty);


private:
    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_COROUTINES_HPP
