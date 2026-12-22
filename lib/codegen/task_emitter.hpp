/// @file
/// @brief Tasks: `cor f()`, `wait t`, cancelling, and the end of a handle.
#ifndef SLANG_LIB_CODEGEN_TASK_EMITTER_HPP
#define SLANG_LIB_CODEGEN_TASK_EMITTER_HPP

#include "emitter_state.hpp"

#include "slang/hir/expressions.hpp"
#include "slang/hir/items.hpp"

#include <llvm/IR/Function.h>
#include <llvm/IR/Value.h>

#include <vector>

namespace slang::codegen {

class IrEmitter;

/// @brief Emits what programs do with tasks, and the coroutine copies of functions.
class TaskEmitter {
public:
    /// @brief Constructs the part.
    /// @param emitter Owning IR emitter.
    explicit TaskEmitter(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Emits the coroutine copy of a function.
    /// @param fn Function for which IrEmitter::has_coro_copy() holds.
    void emit_coroutine_copy(const HirFunction& fn);

    /// @brief Emits `cor f(...)`.
    ///
    /// The task is made first, since the result goes straight into it.
    /// @param call Call with `is_coro_spawn`.
    /// @param result Type of the called function's result.
    /// @return The handle.
    llvm::Value* emit_start(const HirCall& call, TypeId result);

    /// @brief Emits `wait t`. Traps when the task was cancelled and has no result.
    /// @param task Handle, which this takes.
    /// @param result Type of the task's result.
    /// @return The result, or null for void.
    llvm::Value* emit_wait(llvm::Value* task, TypeId result);

    /// @brief Emits waiting for the end of a task for a limited time.
    /// @param task Handle, which stays with the caller.
    /// @param nanoseconds The time.
    /// @return Whether the task is done, as an `i1`.
    llvm::Value* emit_done_within(llvm::Value* task, llvm::Value* nanoseconds);

    /// @brief Emits cancelling a task and waiting for its destructors: `t.cancel()` and the
    ///        destructor of a handle.
    /// @param task Handle, which this takes.
    void emit_cancel(llvm::Value* task);

private:
    llvm::Function* emit_wrapper(const HirCall& call, TypeId result,
                                 const std::vector<llvm::Value*>& args);

    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_TASK_EMITTER_HPP
