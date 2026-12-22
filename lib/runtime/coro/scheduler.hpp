/// @file
/// @brief The queues, the workers and the monitor of a running program.
///
/// Purpose: owns the parts and passes ready tasks between them. It decides nothing about
/// waiting: things to wait for know tasks and records, not the scheduler.
///
/// Any thread may call submit(). There is at most one scheduler at a time.
#ifndef SLANG_RUNTIME_CORO_SCHEDULER_HPP
#define SLANG_RUNTIME_CORO_SCHEDULER_HPP

#include "detached_tasks.hpp"
#include "monitor.hpp"
#include "outside_events.hpp"
#include "ready_queue.hpp"
#include "sync_layer.hpp"
#include "task.hpp"
#include "worker.hpp"
#include "worker_pool.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace slang::rt {

/// @brief What the environment of the program asks for.
struct SchedulerSettings {
    WorkerPool::Limits limits;
    bool has_monitor = true;
    std::uint64_t seed = 0; ///< 0: not repeatable; else tasks yield and are taken at random
};

/// @brief Runs tasks. See the head of this file.
class Scheduler {
public:
    /// @brief A scheduler without threads; the first task starts them.
    /// @param settings Sizes and switches.
    explicit Scheduler(const SchedulerSettings& settings);
    /// @brief Joins the threads of the pool. A thread from elsewhere that wakes a task,
    ///        such as one of a C library, must be done with that before.
    ~Scheduler();
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    /// @brief The scheduler of the running program.
    /// @return Null before the first one is made and after it is gone.
    [[nodiscard]] static Scheduler* current() noexcept;

    /// @brief Puts a ready task into a queue and sees to it that a worker takes it.
    /// @param task Task that is `Queued`.
    /// @param placement Where in the queue.
    void submit(Task& task, Placement placement);

    /// @brief Runs @p main_task on the calling thread, with others beside it, until done.
    /// @param main_task Task with a reference that the caller keeps.
    void run_main(Task& main_task);

    /// @brief Looks for a task: own lane, then the shared queue, then the other lanes.
    ///
    /// Now and then it begins with another queue, each in its turn, because the tasks
    /// of a lane whose workers block would wait forever while all others are busy.
    /// @param worker Worker that asks.
    /// @param turn How many turns it has had.
    /// @return A task out of its queue, or null.
    [[nodiscard]] Task* find_task(Worker& worker, std::uint64_t turn);

    /// @brief Whether any queue has a task. Sequentially consistent, as WorkerPool needs.
    /// @return True when a worker would find something.
    [[nodiscard]] bool has_ready_tasks() const noexcept;

    /// @brief Wakes those who wait for something outside that has happened, when no worker
    ///        watches. Any thread.
    void look_outside();

    /// @brief Called when the last worker is about to sleep. Stops the program when
    ///        nothing can go on any more, see deadlock.hpp.
    void on_all_sleep();

    /// @brief At the end of a test: lets its detached tasks run until all of them wait,
    ///        and stops the program when they would wait forever.
    /// @param longest_wait_ns How long to wait for tasks that run on and on.
    void stop_if_tasks_are_left(std::int64_t longest_wait_ns);

    /// @brief Lets run_main() return. Called after the task of `main` has finished.
    void on_main_ended();

    /// @brief Cancels the detached tasks and waits for them, after `main` has returned.
    /// @param longest_wait_ns How long to wait for tasks that do not stop.
    /// @return False when some still run. Then the scheduler must not be destroyed.
    [[nodiscard]] bool end_detached_tasks(std::int64_t longest_wait_ns)
    {
        return detached_tasks_.cancel_all_and_wait(longest_wait_ns);
    }

    [[nodiscard]] DetachedTasks& detached_tasks() noexcept { return detached_tasks_; }
    [[nodiscard]] WorkerPool& pool() noexcept { return pool_; }
    [[nodiscard]] OutsideEvents& events() noexcept { return events_; }
    [[nodiscard]] const SchedulerSettings& settings() const noexcept { return settings_; }

private:
    /// How many turns until find_task() begins elsewhere; a prime, so that no pattern
    /// in the program always falls on the same turn.
    static constexpr std::uint64_t kTurnsUntilElsewhere = 61;

    [[nodiscard]] ReadyQueue& lane_of(const Worker& worker) noexcept
    {
        return lanes_[worker.number % settings_.limits.cores];
    }
    [[nodiscard]] Task* steal_for(Worker& worker);

    const SchedulerSettings settings_;
    const std::unique_ptr<ReadyQueue[]> lanes_; // one for each core
    ReadyQueue shared_queue_;                   // from threads that are no workers
    DetachedTasks detached_tasks_;
    OutsideEvents events_;
    WorkerPool pool_;
    Monitor monitor_;
    Task* main_task_ = nullptr; // set before any other thread can see it; gone after main
    Worker* main_worker_ = nullptr;
    sync::Atomic<bool> main_has_ended_{false};
    sync::Atomic<sync::Signal*> waits_until_all_sleep_{nullptr};
    sync::Atomic<bool> has_reported_deadlock_{false};
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_SCHEDULER_HPP
