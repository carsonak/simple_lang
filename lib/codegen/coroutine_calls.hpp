/// @file
/// @brief Everything at which a coroutine function can stop: calls, waits, yields.
///
/// Each of these leads out of the function when the task was cancelled. How a function
/// learns of a cancel depends on where it stopped:
///  - after a wait, the runtime says whether the wait or the cancel came first;
///  - after a call, the called function has left a mark in the header of this one;
///  - at a yield and in loops, it asks.
/// It never asks after a call or a wait that ended well, because the value from there
/// would be lost.
#ifndef SLANG_LIB_CODEGEN_COROUTINE_CALLS_HPP
#define SLANG_LIB_CODEGEN_COROUTINE_CALLS_HPP

#include "emitter_state.hpp"

#include <llvm/ADT/STLFunctionalExtras.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Value.h>

#include <string>
#include <string_view>
#include <vector>

namespace slang::codegen {

class IrEmitter;

/// @brief Whether a cancel can reach what is emitted.
enum class Cancel : bool {
    Impossible, ///< inside cleanup code, which runs to its end
    Possible,
};

/// @brief Emits calls, waits and yields in coroutine functions, and what stands for them
///        in plain ones.
class CoroutineCalls {
public:
    /// @brief Constructs the part.
    /// @param emitter Owning IR emitter.
    explicit CoroutineCalls(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Emits a call of a coroutine function from another one.
    /// @param callee_name HIR name of the function.
    /// @param args Arguments, with the hidden region if it takes one.
    /// @param result HIR type of the result.
    /// @param cancel Whether this can be cancelled.
    /// @return The result, or null for void.
    llvm::Value* emit_call(const std::string& callee_name,
                           const std::vector<llvm::Value*>& args, TypeId result,
                           Cancel cancel = Cancel::Possible);

    /// @brief Emits an operation of the runtime that may wait, see `rt_coro.h`.
    /// @param name Name of the operation, such as `slang_rt_chan_send`.
    /// @param args Its arguments.
    /// @param result What it gives; may be void.
    /// @param cancel Whether this can be cancelled.
    /// @param on_cancel Emits what is to be cleaned up before the function's own
    ///        cleanups when it was cancelled, or null.
    /// @return The result, or null for void.
    llvm::Value* emit_operation(std::string_view name,
                                const std::vector<llvm::Value*>& args, llvm::Type* result,
                                Cancel cancel = Cancel::Possible,
                                llvm::function_ref<void()> on_cancel = nullptr);

    /// @brief Emits `yield;`.
    void emit_yield();

    /// @brief Makes the constant that a function value or an interface table points to:
    ///        `{plain, coro, start}`.
    ///
    /// A call through it takes `coro` inside a coroutine, or `plain` when `coro` is null.
    /// `cor` takes `start`, which also exists for a function that never waits but has a
    /// loop: its ordinary calls stay plain.
    /// @param name Unique stem of the symbol.
    /// @param plain Plain function, or null.
    /// @param coro Coroutine function, or null when there is none.
    /// @param may_suspend Whether ordinary calls in a coroutine need @p coro.
    /// @return The constant.
    llvm::GlobalVariable* fn_descriptor(const std::string& name, llvm::Constant* plain,
                                        llvm::Constant* coro, bool may_suspend);

    /// @brief Emits a call through a function value.
    /// @param fn_val `{descriptor, environment}`.
    /// @param args Arguments, with the active region.
    /// @param result HIR type of the result.
    /// @param starts_task Whether `cor` makes the call, see fn_descriptor().
    /// @return The result, or null for void.
    llvm::Value* emit_indirect_call(llvm::Value* fn_val,
                                    const std::vector<llvm::Value*>& args, TypeId result,
                                    bool starts_task = false);

    /// @brief Emits a call through a descriptor.
    /// @param descriptor Address of a constant made by fn_descriptor().
    /// @param args All arguments.
    /// @param result HIR type of the result.
    /// @param starts_task Whether `cor` makes the call, see fn_descriptor().
    /// @return The result, or null for void.
    llvm::Value* emit_descriptor_call(llvm::Value* descriptor,
                                      const std::vector<llvm::Value*>& args,
                                      TypeId result, bool starts_task = false);

    /// @brief Blocks of the check at the head of a loop, see begin_loop_check().
    struct LoopCheck {
        llvm::BasicBlock* yield = nullptr; ///< Yields; empty until finish_loop_check().
        llvm::BasicBlock* turn = nullptr;  ///< The turn of the loop itself.
    };

    /// @brief Asks at the head of a loop, before anything else of a turn, whether to yield.
    ///
    /// The builder has to be in the loop's empty header and moves to the block
    /// where the turn begins. The code is right as it is, with a question on
    /// every turn; `CoroLoopsPass` makes it cheap and relies on this shape.
    /// @return Blocks to give to finish_loop_check() once the body is emitted.
    LoopCheck begin_loop_check();

    /// @brief Fills in the block that yields, or leaves the function when cancelled.
    ///
    /// Comes after the body: only then are the ownership flags known that the
    /// cleanup of a cancelled coroutine reads. The builder stays where it is.
    /// @param check Result of begin_loop_check(); `cleanups_` must be the same as there.
    void finish_loop_check(const LoopCheck& check);

private:
    void emit_stop();
    void emit_run_child(llvm::Value* child, Cancel cancel);
    void leave_if(llvm::Value* is_cancelled, llvm::function_ref<void()> on_cancel);

    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_COROUTINE_CALLS_HPP
