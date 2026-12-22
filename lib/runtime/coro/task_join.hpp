/// @file
/// @brief Waiting for another task: `wait t`, and what the destructor of a handle does.
///
/// Both end with the handle gone. `wait t` can be cancelled, and then leaves the handle
/// to its caller, who has to drop it. Dropping cancels the other task and waits until its
/// destructors have run, and cannot be cancelled itself, so that no task outlives the one
/// that owns it.
#ifndef SLANG_RUNTIME_CORO_TASK_JOIN_HPP
#define SLANG_RUNTIME_CORO_TASK_JOIN_HPP

#include "task.hpp"
#include "timer_heap.hpp"
#include "wait_operation.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief `wait t`: waits until a task is done and takes its result.
class JoinOperation : public WaitOperation {
public:
    static constexpr WaitKind kKind = WaitKind::Task; ///< for reports
    using WaitOperation::WaitOperation;

    /// @brief Starts waiting.
    /// @param target Task to wait for; the caller gives its handle.
    /// @param result Where the result goes; may be null when it has no size.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(Task* target, void* result);

    /// @brief Moves the result and gives the handle back.
    /// @param has_result 0 when the task was cancelled before its end.
    /// @return False when the waiting task was cancelled. It then still has the handle.
    [[nodiscard]] bool finish(std::int32_t& has_result);

private:
    Task* target_ = nullptr;
    void* result_ = nullptr;
    WaitNode node_;
};

/// @brief `t.wait_timeout(d)`, first half: waits until a task is done or a time has
///        passed. The handle stays with the caller, who then takes the result with
///        JoinOperation, or still has the running task.
class DoneWithinOperation : public WaitOperation {
public:
    static constexpr WaitKind kKind = WaitKind::TaskForAWhile; ///< for reports
    using WaitOperation::WaitOperation;

    /// @brief Starts waiting.
    /// @param target Task whose handle the caller has.
    /// @param duration_ns How long at most; without waiting when it is not above 0.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(Task* target, std::int64_t duration_ns);
    /// @brief Ends waiting.
    /// @param is_done Set to 1 when the task is done, else to 0.
    /// @return False when the waiting coroutine was cancelled.
    [[nodiscard]] bool finish(std::int32_t& is_done);

private:
    Task* target_ = nullptr;
    WaitNode joiner_; // the two records are set once they are linked
    WaitNode timer_;
};

/// @brief The same on a thread that cannot stop its function. Its own clock is enough.
/// @param target Task whose handle the caller has.
/// @param duration_ns How long at most.
/// @return Whether the task is done.
[[nodiscard]] bool done_within_in_thread(Task& target, std::int64_t duration_ns);

/// @brief Destructor of a handle: cancels a task, waits until it is done, and gives the
///        handle back.
class DropOperation : public WaitOperation {
public:
    static constexpr WaitKind kKind = WaitKind::Task; ///< for reports
    /// @brief A drop in a coroutine.
    /// @param task Task that is running.
    explicit DropOperation(Task& task) noexcept : WaitOperation(protect(task)) {}
    /// @brief A drop on a plain thread.
    /// @param signal What the thread sleeps on.
    explicit DropOperation(sync::Signal& signal) noexcept : WaitOperation(signal) {}

    /// @brief Cancels and starts waiting.
    /// @param target Task whose handle the caller gives.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(Task* target);

    /// @brief Gives the handle back, and destroys the result if there is one.
    /// @param out Unused.
    /// @return Always true.
    [[nodiscard]] bool finish(Nothing& out);

private:
    static Task& protect(Task& task) noexcept
    {
        ++task.private_.cleanup_depth;
        return task;
    }

    Task* target_ = nullptr;
    WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_TASK_JOIN_HPP
