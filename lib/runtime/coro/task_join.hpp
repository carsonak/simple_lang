/// @file
/// @brief Waiting until a task is done.
///
/// Used by `wait t`, by `t.cancel()` after request_cancel(), and by the destructor of a
/// handle. The three differ only in what they do with the result afterwards.
#ifndef SLANG_RUNTIME_CORO_TASK_JOIN_HPP
#define SLANG_RUNTIME_CORO_TASK_JOIN_HPP

#include "task.hpp"
#include "wait_operation.hpp"

namespace slang::rt {

/// @brief Result of an operation that gives nothing.
struct Nothing {};

/// @brief Waits until a task is done. Its handle must stay with the caller meanwhile.
class JoinOperation : public WaitOperation {
public:
    using WaitOperation::WaitOperation;

    /// @brief Starts waiting.
    /// @param target Task to wait for.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(Task* target);

    /// @brief Ends the operation.
    /// @param out Unused.
    /// @return False when the waiting task was cancelled; @p target may still run.
    [[nodiscard]] bool finish(Nothing& out);

private:
    Task* target_ = nullptr;
    WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_TASK_JOIN_HPP
