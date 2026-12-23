/// @file
/// @brief What every operation that may wait has in common, and how compiled code calls
///        it.
///
/// An operation is a class derived from WaitOperation with
///
///     bool start(arguments...);   // true: the caller has to stop until it is woken
///     bool finish(Result& out);   // false: cancelled, `out` is not set
///     static constexpr WaitKind kKind; // for reports
///
/// `start` has three steps:
///  1. was_cancelled_before() -> return false.
///  2. Under the lock of the thing: is it ready? Then take it and return false.
///     Otherwise link a node.
///  3. return stop_until_woken().
///
/// `finish` takes nodes out that may still be linked, and returns end().
///
/// From one such class, run_in_thread(), start_in_coroutine() and finish_in_coroutine()
/// make the three functions that compiled code calls. So a new kind of wait needs
/// nothing else, neither in the compiler nor in the scheduler.
///
/// Why the order matters: until step 2 has linked a node nobody else knows the record,
/// so whoever finds the thing ready can take it without having to win a claim first. A
/// cancel that comes between 2 and 3 is seen in 3.
#ifndef SLANG_RUNTIME_CORO_WAIT_OPERATION_HPP
#define SLANG_RUNTIME_CORO_WAIT_OPERATION_HPP

#include "deadlock.hpp"
#include "sync_layer.hpp"
#include "task.hpp"
#include "wait_record.hpp"
#include "worker.hpp"

#include "slang/runtime/coroutine_layout.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>

namespace slang::rt {

/// @brief Result of an operation that gives nothing.
struct Nothing {};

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
    /// @brief An operation of a plain thread, which cannot be cancelled.
    /// @param signal What the thread sleeps on.
    explicit WaitOperation(sync::Signal& signal) noexcept : record_(signal) {}
    WaitOperation(const WaitOperation&) = delete;
    WaitOperation& operator=(const WaitOperation&) = delete;

protected:
    ~WaitOperation() = default;

    /// @brief Whether the task was cancelled before the operation, which ends it then.
    /// @return True: `start` has to return false at once.
    [[nodiscard]] bool was_cancelled_before() noexcept
    {
        Task* const task = record_.task();
        return task != nullptr && task->cancel_requested() && record_.try_cancel();
    }

    /// @brief Last step of `start`, after the nodes were linked and the locks given back.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool stop_until_woken()
    {
        Task* const task = record_.task();
        waits_ = task == nullptr || task->begin_wait(record_);
        // Only waits for something that a certain task holds can close a circle.
        if (waits_ && task != nullptr && has_holder(task->private_.wait_reason.kind))
            stop_if_in_circle(*task);
        return waits_;
    }

    /// @brief Whether a cancel ended the operation, so that a node may still be linked.
    /// @return False also before the operation has ended.
    [[nodiscard]] bool was_cancelled() const noexcept { return record_.was_cancelled(); }

    /// @brief Last step of `finish`: nobody reaches the record any more, nor through it what
    ///        was waited for. So only after this may `finish` give up a reference to that.
    /// @return False when the operation was cancelled.
    [[nodiscard]] bool end()
    {
        if (waits_ && record_.task() != nullptr)
            record_.task()->end_wait();
        return !record_.was_cancelled();
    }

    /// @brief Where the program waits, for reports.
    /// @return Code address, or 0 in a function that is no coroutine.
    [[nodiscard]] std::uintptr_t place() const noexcept
    {
        const Task* const task = record_.task();
        return task != nullptr ? task->private_.wait_reason.place : 0;
    }

    WaitRecord record_; ///< The wait; the nodes of the derived class point to it.

private:
    static bool has_holder(WaitKind kind) noexcept
    {
        return kind == WaitKind::Task || kind == WaitKind::Mutex || kind == WaitKind::RwLock;
    }

    bool waits_ = false;
};

/// @brief What an operation waits for, out of the arguments of its `start`.
/// @param first The first one; the others do not matter.
/// @return It, when it is a pointer.
template <class First, class... Others>
const void* waited_thing(First first, Others... /*others*/) noexcept
{
    if constexpr (std::is_pointer_v<First>)
        return first;
    else
        return nullptr;
}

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
        stop_if_only_thread_waits(Operation::kKind);
        const BlockingScope makes_up_for_this_worker;
        signal.sleep();
    }
    Result result{};
    [[maybe_unused]] const bool was_ended_normally = operation.finish(result);
    assert(was_ended_normally);
    return result;
}

/// @brief First half of an operation in a coroutine.
/// @tparam Operation Class derived from WaitOperation; its `kKind` says what it waits for.
/// @param storage SLANG_WAIT_OPERATION_BYTES in the frame, kept until the second half.
/// @param task Task that is running.
/// @param arguments For Operation::start().
/// @return 1 when the coroutine has to stop, 0 when it goes on with the second half.
template <class Operation, class... Arguments>
std::int32_t start_in_coroutine(void* storage, Task& task, Arguments... arguments)
{
#ifndef SLANG_RT_SIMULATED // whose locks and atomics are larger
    static_assert(sizeof(Operation) <= SLANG_WAIT_OPERATION_BYTES);
#endif
    static_assert(alignof(Operation) <= 16);
    task.private_.wait_reason.kind = Operation::kKind;
    task.private_.wait_reason.thing = waited_thing(arguments...);
    if ((new (storage) Operation(task))->start(arguments...)) {
        task.private_.stop_reason = StopReason::Waits;
        return 1;
    }
    if (--task.private_.operations_left > 0)
        return 0;
    task.private_.stop_reason = StopReason::Yields; // it has the result, and waits for
    return 1;                                       // its next turn only
}

/// @brief Second half, after the coroutine was woken or did not stop.
/// @tparam Operation Class given to start_in_coroutine().
/// @tparam Result What it gives.
/// @param storage The same storage.
/// @param result Set unless cancelled; may be null.
/// @return 1 when the operation was cancelled, else 0.
template <class Operation, class Result>
std::int32_t finish_in_coroutine(void* storage, Result* result)
{
    Operation* const operation = std::launder(static_cast<Operation*>(storage));
    Result ignored{};
    const bool was_ended_normally =
        operation->finish(result != nullptr ? *result : ignored);
    std::destroy_at(operation);
    return was_ended_normally ? 0 : 1;
}

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_WAIT_OPERATION_HPP
