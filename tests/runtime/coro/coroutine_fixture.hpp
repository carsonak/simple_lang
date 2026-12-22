/// @file
/// @brief Coroutines written in C++ that run on the language's scheduler.
///
/// Purpose: tests of the runtime need functions that stop and go on. C++ coroutines have
/// the same frames as compiled ones (both come from `llvm.coro`), so a test can say in a
/// few lines what would take a program and a compiler otherwise:
///
///     TestCoroutine child(int& out) { out = 1; co_await yield_turn(); }
///     TestCoroutine parent(int& out) { Task* t = spawn(child(out)); co_await join(t); }
#ifndef SLANG_TESTS_RUNTIME_CORO_COROUTINE_FIXTURE_HPP
#define SLANG_TESTS_RUNTIME_CORO_COROUTINE_FIXTURE_HPP

#include "coroutine_memory.hpp"
#include "exit_wait.hpp"
#include "scheduler.hpp"
#include "task.hpp"
#include "task_join.hpp"
#include "wait_operation.hpp"
#include "worker.hpp"

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <tuple>

namespace slang::rt::test {

/// @brief What a coroutine function of a test returns: a call that has not begun.
struct TestCoroutine {
    struct promise_type {
        FrameHeader header;

        TestCoroutine get_return_object() noexcept
        {
            header.handle =
                std::coroutine_handle<promise_type>::from_promise(*this).address();
            return {&header};
        }
        std::suspend_always initial_suspend() noexcept { return {}; }
        /// Stops for good; whoever called it destroys the frame, as compiled code does.
        struct GoBackToCaller {
            [[nodiscard]] bool await_ready() const noexcept { return false; }
            void await_suspend(std::coroutine_handle<promise_type> ended) const noexcept
            {
                const FrameHeader& ended_header = ended.promise().header;
                Task::Private& task = ended_header.task->private_;
                if (ended_header.caller == nullptr) {
                    task.stop_reason = StopReason::Ends;
                    return;
                }
                task.frame = ended_header.caller;
                task.stop_reason = StopReason::SwitchFrame;
            }
            void await_resume() const noexcept {}
        };
        GoBackToCaller final_suspend() noexcept { return {}; }
        void return_void() noexcept {}
        [[noreturn]] void unhandled_exception() noexcept { std::terminate(); }
    };

    FrameHeader* header;

    /// @name `co_await function(...)`: a call
    /// @{
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<promise_type> caller) const noexcept
    {
        header->caller = &caller.promise().header;
        header->task = header->caller->task;
        header->task->private_.frame = header;
        header->task->private_.stop_reason = StopReason::SwitchFrame;
    }
    void await_resume() const
    {
        std::coroutine_handle<>::from_address(header->handle).destroy();
    }
    /// @}
};

/// @brief The task that the calling coroutine belongs to.
/// @return The running task.
inline Task& this_task() { return *Worker::current()->running_task(); }

/// @brief Makes a task of a call, without queueing it.
/// @param call Call that has not begun.
/// @return Task with two references, one of them the caller's.
inline Task& task_of(TestCoroutine call)
{
    Task& task = new_task(0, nullptr);
    call.header->task = &task;
    task.private_.frame = call.header;
    return task;
}

/// @brief What `cor f()` does.
/// @param call Call that has not begun.
/// @return The handle: join it, then give its reference back.
inline Task* spawn(TestCoroutine call)
{
    Task& task = task_of(call);
    submit(task, Placement::Next);
    return &task;
}

/// @brief `co_await` for any operation that may wait; gives whether it ended normally.
/// @tparam Operation Class derived from WaitOperation.
/// @tparam Result What it gives.
template <class Operation, class Result, class... Arguments>
struct Await {
    std::tuple<Arguments...> arguments;
    Result* result = nullptr;
    alignas(16) std::byte storage[sizeof(Operation)];

    [[nodiscard]] bool await_ready()
    {
        return std::apply(
            [&](auto... each) {
                return start_in_coroutine<Operation>(storage, this_task(), each...) == 0;
            },
            arguments);
    }
    void await_suspend(std::coroutine_handle<> /*caller*/) const noexcept {}
    [[nodiscard]] bool await_resume()
    {
        return finish_in_coroutine<Operation>(storage, result) == 0;
    }
};

/// @brief Makes an Await.
/// @tparam Operation Class derived from WaitOperation.
/// @param result Where the result goes, or null.
/// @param arguments For Operation::start().
template <class Operation, class Result, class... Arguments>
auto run_operation(Result* result, Arguments... arguments)
{
    return Await<Operation, Result, Arguments...>{
        .arguments = {arguments...}, .result = result, .storage = {}};
}

/// @brief `co_await yield_turn()`.
struct yield_turn {
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> /*caller*/) const noexcept
    {
        this_task().private_.stop_reason = StopReason::Yields;
    }
    void await_resume() const noexcept {}
};

/// @brief `co_await join(t)`: waits until the task is done, and gives its handle back.
/// @param target Task whose handle the caller has.
/// @return False when the waiting task was cancelled. It then has the handle still.
inline auto join(Task* target)
{
    return run_operation<JoinOperation>(static_cast<std::int32_t*>(nullptr), target,
                                        static_cast<void*>(nullptr));
}

/// @brief `co_await cancel_and_drop(t)`: what the destructor of a handle does.
/// @param target Task whose handle the caller has.
inline auto cancel_and_drop(Task* target)
{
    return run_operation<DropOperation>(static_cast<Nothing*>(nullptr), target);
}

/// @brief Runs a call as `main` on a scheduler of its own, and ends detached tasks.
/// @param settings Workers, monitor, seed.
/// @param main_call Call that has not begun; made after the scheduler exists.
template <class MainCall>
void run_program(const SchedulerSettings& settings, MainCall main_call)
{
    Scheduler scheduler(settings);
    Task& main_task = task_of(main_call());
    scheduler.run_main(main_task);
    main_task.drop_reference();
    (void)end_detached_tasks(scheduler, ExitWait{}, sync::now_ns());
}

} // namespace slang::rt::test

#endif // SLANG_TESTS_RUNTIME_CORO_COROUTINE_FIXTURE_HPP
