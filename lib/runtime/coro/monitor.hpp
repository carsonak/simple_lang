/// @file
/// @brief A thread that looks at long turns.
///
/// Purpose: a coroutine that computes for long is asked to yield, and a worker that does
/// not come back (a plain function that loops or blocks) is made up for with one more
/// place. The monitor never takes anything from a worker.
///
/// It starts with the first task beside `main`, and sleeps without waking up while every
/// worker rests, so that an idle program costs nothing.
///
/// No correctness may depend on it: without a monitor everything still gets its turn,
/// except beside code that never yields.
#ifndef SLANG_RUNTIME_CORO_MONITOR_HPP
#define SLANG_RUNTIME_CORO_MONITOR_HPP

#include "sync_layer.hpp"

#include <cstdint>

namespace slang::rt {

class WorkerPool;

/// @brief Watches the turns of all workers. See the head of this file.
class Monitor {
public:
    /// Time between two looks.
    static constexpr std::int64_t kPeriodNs = 10'000'000;

    /// @brief A monitor that does not run yet.
    /// @param pool Workers to watch.
    explicit Monitor(WorkerPool& pool) noexcept : pool_(pool) {}

    /// @brief Starts its thread; later calls do nothing. Any thread may call it.
    void start_once()
    {
        if (!is_started_.load(std::memory_order_relaxed) && !is_started_.exchange(true))
            start_thread();
    }
    /// @brief Ends its thread, if it runs. Nobody may call start_once() any more.
    void stop();

private:
    void start_thread();
    void run();

    WorkerPool& pool_;
    sync::Signal signal_;
    sync::Thread thread_;
    bool has_thread_ = false; // set by the thread that starts it, read after all others ended
    sync::Atomic<bool> is_started_{false};
    sync::Atomic<bool> is_stopping_{false};
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_MONITOR_HPP
