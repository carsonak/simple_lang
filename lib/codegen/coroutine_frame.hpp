/// @file
/// @brief The skeleton around the body of a coroutine function.
///
/// A coroutine function is made of a *ramp*, which gets memory for a frame, stores the
/// arguments in it and returns it without having run anything, and of the body, which can
/// stop and go on. `llvm.coro.*` cuts one function into these parts.
///
/// Contract with the runtime (`coroutine_layout.h`):
///  - The first parameter points to where the result goes. It is never null, unless the
///    result has no size.
///  - The ramp returns the address of the FrameHeader. Whoever called it sets `task` and
///    `caller` before the function may run.
///  - At its end the function says who goes on, and stops for good. Whoever called it
///    destroys the frame then: the calling function, or the runtime.
#ifndef SLANG_LIB_CODEGEN_COROUTINE_FRAME_HPP
#define SLANG_LIB_CODEGEN_COROUTINE_FRAME_HPP

#include "emitter_state.hpp"

#include <llvm/ADT/STLFunctionalExtras.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Value.h>

#include <cstdint>
#include <string_view>

namespace slang::codegen {

class IrEmitter;

/// @brief Emits one coroutine function: begin(), then the body, then finish().
class CoroutineFrame {
public:
    /// @brief Prepares nothing yet.
    /// @param emitter Owning IR emitter.
    explicit CoroutineFrame(IrEmitter& emitter) : e_(emitter) {}

    /// @brief Emits everything up to the body, and makes @p fn the function in work.
    ///
    /// A task that was cancelled before it began leaves here, after the cleanups that
    /// @p store_arguments has registered.
    /// @param fn Empty function; its first parameter is the place of the result.
    /// @param name Name for reports.
    /// @param store_arguments Emits storing the other parameters in slots of the frame.
    void begin(llvm::Function& fn, std::string_view name,
               llvm::function_ref<void()> store_arguments);

    /// @brief Emits a normal end: stores the result and leaves.
    /// @param value Result, or null.
    void emit_return(llvm::Value* value);

    /// @brief Emits an end because of a cancel: runs all cleanups, and tells whoever
    ///        called that there is no result.
    /// @param before_cleanups Emits more to clean up first, or null.
    void emit_leave_cancelled(llvm::function_ref<void()> before_cleanups);

    /// @brief Emits the end of the function, after the body.
    void finish();

    /// @brief Emits the address of a field of the running function's header.
    /// @param offset One of `SLANG_FRAME_*`.
    /// @return Its address.
    llvm::Value* header_field(std::uint64_t offset);

    /// @brief Emits loading the running task.
    /// @return The task.
    llvm::Value* load_task();

private:
    llvm::Value* emit_ramp(std::string_view name);
    void emit_suspend(bool is_final, llvm::BasicBlock* resumed);

    IrEmitter& e_;
};

/// @brief Sets the function in work aside while another one is emitted, and brings it
///        back at the end of the scope.
class OtherFunctionScope {
public:
    /// @brief Starts with nothing open: no locals, cleanups or loops.
    /// @param emitter Owning IR emitter.
    explicit OtherFunctionScope(IrEmitter& emitter);
    ~OtherFunctionScope();
    OtherFunctionScope(const OtherFunctionScope&) = delete;
    OtherFunctionScope& operator=(const OtherFunctionScope&) = delete;

private:
    IrEmitter& e_;
    FnState saved_;
    llvm::IRBuilderBase::InsertPointGuard insert_point_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_COROUTINE_FRAME_HPP
