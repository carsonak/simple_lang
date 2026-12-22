/// @file
/// @brief What every operation that may wait has in common, and how compiled code calls
///        it.
///
/// An operation is a class derived from WaitOperation with
///
///     bool start(arguments...);  // true: the caller has to stop until it is woken
///     bool finish(Result& out);  // false: cancelled, `out` is not set
///
/// `start` calls begin(), looks at its thing under the thing's lock, and then either
/// takes what is there after claim_for_itself(), or links a node. `finish` unlinks the
/// nodes that are left and calls end().
///
/// From one such class, run_in_thread(), start_in_coroutine() and finish_in_coroutine()
/// make the three functions that compiled code calls. So a new kind of wait needs
/// nothing else, neither in the compiler nor in the scheduler.
///
/// What always holds: once begin() has succeeded, every path either claims the record
/// for itself and does not stop, or stops and is woken exactly once. A cancel may claim
/// the record at any moment in between, so a thing that is ready must not simply be
/// taken.
#ifndef SLANG_RUNTIME_CORO_WAIT_OPERATION_HPP
#define SLANG_RUNTIME_CORO_WAIT_OPERATION_HPP

#include "sync_layer.hpp"
#include "task.hpp"
#include "wait_record.hpp"
#include "worker.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

namespace slang::rt {

/// Bytes that compiled code reserves in a frame for an operation with one node.
inline constexpr std::size_t kWaitOperationBytes = 128;

/// @brief Base of all operations that may wait. See the head of this file.
class WaitOperation {
public:
    /// @brief An operation of a coroutine.
    /// @param task Task that is running.
    explicit WaitOperation(Task& task) noexcept
        : record_(task,
                  task.private_.cleanup_depth > 0 ? Cancellable::No : Cancellable::Yes)
    {
    }
    /// @brief An operation of a plain thread.
    /// @param signal What the thread sleeps on.
    explicit WaitOperation(sync::Signal& signal) noexcept : record_(signal) {}
    WaitOperation(const WaitOperation&) = delete;
    WaitOperation& operator=(const WaitOperation&) = delete;

protected:
    ~WaitOperation() = default;

    /// @brief Makes the operation reachable for a cancel.
    /// @return False when the task is cancelled already; then only end() is left to do.
    [[nodiscard]] bool begin()
    {
        has_begun_ = record_.task() == nullptr || record_.task()->begin_wait(record_);
        return has_begun_;
    }

    /// @brief Ends the wait before it started, to take what is there.
    /// @return False when a cancel was faster. Then nothing may be taken, and the caller
    ///         has to stop, since the cancel wakes it.
    [[nodiscard]] bool claim_for_itself() noexcept { return record_.try_claim(0); }

    /// @brief Makes the operation unreachable. Its nodes must have left all lists.
    /// @return False when the wait was cancelled.
    [[nodiscard]] bool end()
    {
        if (!has_begun_)
            return false;
        if (record_.task() != nullptr)
            record_.task()->end_wait();
        return !record_.was_cancelled();
    }

    WaitRecord record_;

private:
    bool has_begun_ = false;
};

/// @brief Runs an operation on a thread that cannot stop its function, only sleep.
/// @tparam Operation Class derived from WaitOperation.
/// @tparam Result What it gives.
/// @param arguments For Operation::start().
/// @return The result.
template <class Operation, class Result, class... Arguments>
Result run_in_thread(Arguments... arguments)
{
    sync::Signal signal;
    Operation operation(signal);
    if (operation.start(arguments...)) {
        const BlockingScope blocks_a_worker;
        signal.sleep();
    }
    Result result{};
    [[maybe_unused]] const bool was_ended_normally = operation.finish(result);
    assert(was_ended_normally);
    return result;
}

/// @brief First half of an operation in a coroutine.
/// @tparam Operation Class derived from WaitOperation.
/// @param storage kWaitOperationBytes in the frame, which stay until the second half.
/// @param task Task that is running.
/// @param arguments For Operation::start().
/// @return 1 when the coroutine has to stop, 0 when it goes on with the second half.
template <class Operation, class... Arguments>
std::int32_t start_in_coroutine(void* storage, Task& task, Arguments... arguments)
{
    static_assert(sizeof(Operation) <= kWaitOperationBytes);
    static_assert(alignof(Operation) <= 16);
    return (new (storage) Operation(task))->start(arguments...) ? 1 : 0;
}

/// @brief Second half, after the coroutine was woken or did not stop.
/// @tparam Operation Class given to start_in_coroutine().
/// @tparam Result What it gives.
/// @param storage The same storage.
/// @param result Set unless cancelled.
/// @return 1 when the operation was cancelled, else 0.
template <class Operation, class Result>
std::int32_t finish_in_coroutine(void* storage, Result& result)
{
    Operation* const operation = std::launder(static_cast<Operation*>(storage));
    const bool was_ended_normally = operation->finish(result);
    std::destroy_at(operation);
    return was_ended_normally ? 0 : 1;
}

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_WAIT_OPERATION_HPP
