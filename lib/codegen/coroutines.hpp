/// @file
/// @brief Stackless LLVM coroutine lowering, tasks, suspending calls, and `select`.

#ifndef SLANG_LIB_CODEGEN_COROUTINES_HPP
#define SLANG_LIB_CODEGEN_COROUTINES_HPP

#include "emitter_state.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/Value.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace slang::codegen {

class IrEmitter;

/// @brief Stackless LLVM coroutine emission, task spawn/wait/cancel, and `select`.
class Coroutines {
public:
    /// @brief Constructs the coroutine emitter part.
    /// @param emitter Owning IR emitter.
    explicit Coroutines(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Returns the LLVM array type `[96 x i8]` representing `SlangTask`.
    /// @return Embedded promise storage type.
    llvm::Type* promise_storage_ty() const;

    /// @brief Emits the stackless LLVM `llvm.coro.*` body (`sym$coro`) for @p fn.
    /// @param fn Suspending HIR function.
    void emit_coro_dual_entry(const HirFunction& fn);

    /// @brief Returns a constant `{ptr plain, ptr coro, ptr start}` descriptor global for @p name.
    ///
    /// A call through the descriptor takes `coro` inside a coroutine, or `plain` when
    /// `coro` is null. `cor` takes `start`, which also exists for a function that
    /// never waits but has a loop: its ordinary calls stay plain.
    /// @param name Unique symbol stem for the descriptor.
    /// @param plain Plain function pointer (or null when suspending-only).
    /// @param coro Coroutine ramp function pointer, or null when there is none.
    /// @param may_suspend Whether ordinary calls in a coroutine need @p coro.
    /// @return Pointer to the constant descriptor global.
    llvm::GlobalVariable* fn_descriptor(const std::string& name,
                                        llvm::Constant* plain,
                                        llvm::Constant* coro, bool may_suspend);

    /// @brief Emits a stackless `llvm.coro.suspend(none, false)` point inside the active `$coro`.
    /// @param check_cancel If true, checks cooperative cancellation on resume and unwinds cleanly.
    void emit_suspend_point(bool check_cancel);

    /// @brief Emits a cooperative cancellation check + cleanup unwind inside the active `$coro`.
    void emit_cancel_check();

    /// @brief Emits a suspending direct call to @p callee_name inside the active `$coro`.
    /// @param callee_name HIR function name of the suspending callee.
    /// @param args Already-evaluated arguments (including hidden region if any).
    /// @param ret_ty HIR return type.
    /// @return Returned value, or `nullptr` for `void`.
    llvm::Value* emit_coro_call(const std::string& callee_name,
                                const std::vector<llvm::Value*>& args,
                                TypeId ret_ty);

    /// @brief Emits a suspending or direct call through a `{ptr desc, ptr env}` function value.
    /// @param fn_val Closure/function value `{ptr desc, ptr env}`.
    /// @param args Evaluated arguments (including trailing region pointer).
    /// @param ret_ty HIR return type.
    /// @param starts_task Whether `cor` makes the call, see fn_descriptor().
    /// @return Returned value, or `nullptr` for `void`.
    llvm::Value* emit_indirect_dispatch(llvm::Value* fn_val,
                                        const std::vector<llvm::Value*>& args,
                                        TypeId ret_ty, bool starts_task = false);

    /// @brief Emits a suspending or direct call through an interface method descriptor slot.
    /// @param desc_ptr Pointer to the descriptor loaded from the interface vtable.
    /// @param args Evaluated arguments (self data ptr, user args, trailing region ptr).
    /// @param ret_ty HIR return type.
    /// @param starts_task Whether `cor` makes the call, see fn_descriptor().
    /// @return Returned value, or `nullptr` for `void`.
    llvm::Value* emit_descriptor_call(llvm::Value* desc_ptr,
                                      const std::vector<llvm::Value*>& args,
                                      TypeId ret_ty, bool starts_task = false);

    /// @brief Starts a call as a single-allocation stackless coroutine `Task![T]`.
    /// @param call Call of a named function, method, interface, or function value.
    /// @param ret HIR type of the task's result.
    /// @return Task handle (`SlangTask*`).
    llvm::Value* emit_coro_spawn(const HirCall& call, TypeId ret);

    /// @brief Awaits @p task (suspending if inside `$coro`) and returns its decoded result.
    /// @param task Consumed `SlangTask*` handle.
    /// @param id HIR result type.
    /// @return Decoded return value, or `nullptr` for `void`.
    llvm::Value* emit_task_wait(llvm::Value* task, TypeId id);

    /// @brief Cancels @p task and awaits its destructors (suspending if inside `$coro`).
    /// @param task Consumed `SlangTask*` handle.
    void emit_task_cancel(llvm::Value* task);

    /// @brief Emits a cooperative `yield;` point (suspending if inside `$coro`).
    void emit_coro_yield();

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

    /// @brief Emits a normal return from the active `$coro` function into `%ret_slot` or `result_word`.
    /// @param val Return value (or `nullptr` for `void`).
    /// @param ret_ty HIR return type.
    void emit_coro_return(llvm::Value* val, TypeId ret_ty);

    /// @brief Tells whether dropping a value of @p type may suspend (`Task` or suspending `drop`).
    /// @param type HIR type to check.
    /// @return `true` if dropping @p type can suspend.
    bool type_drop_suspends(TypeId type) const;

    /// @brief Emits a `select` expression over channels.
    /// @param hs HIR select node.
    /// @param res_ty HIR result type.
    /// @return Yielded value, or `nullptr` for `void`.
    llvm::Value* emit_select(const HirSelect& hs, TypeId res_ty);

private:
    /// @brief Suspends on a child `$coro` frame, destroys it on resume, and loads `%ret_slot`.
    llvm::Value* await_child_frame(llvm::Value* child, llvm::AllocaInst* ret_slot,
                                   llvm::Type* llvm_ret_ty);

    /// @brief Recursive helper for type_drop_suspends().
    bool type_drop_suspends_impl(TypeId type, std::vector<TypeId>& seen) const;

    IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_COROUTINES_HPP
