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
#include <functional>
#include <memory>

namespace slang::rt {

/// @brief What the environment of the program asks for.
struct SchedulerSettings {
    WorkerPool::Limits limits; ///< how many workers and threads
    bool has_monitor = true;   ///< false: a task that never stops keeps its worker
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

    /// @brief What to do as soon as `main` has ended, on the thread where that happens.
    ///
    /// The argument tells whether it is the thread that called run_main(). When it is not,
    /// that one may be busy with another task, even forever, so the function should not
    /// return before the program may end; until then run_main() goes on running tasks.
    using OnMainEnded = std::function<void(bool is_first_thread)>;

    /// @brief Runs @p main_task on the calling thread, with others beside it, until done.
    /// @param main_task Task with a reference that the caller keeps.
    /// @param on_main_ended See above; may be empty.
    void run_main(Task& main_task, OnMainEnded on_main_ended = {});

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
    /// @param deadline_ns When to stop looking, by sync::now_ns().
    /// @return False when some still ran then, so that nobody knows.
    [[nodiscard]] bool stop_if_tasks_are_left(std::int64_t deadline_ns);

    /// @brief Lets run_main() return. Called after the task of `main` has finished.
    /// @param worker The calling worker, which has run the end of it.
    void on_main_ended(const Worker& worker);

    /// @brief The tasks that nobody waits for.
    /// @return Lives as long as the scheduler, as do the next three.
    [[nodiscard]] DetachedTasks& detached_tasks() noexcept { return detached_tasks_; }
    /// @brief The threads.
    /// @return See detached_tasks().
    [[nodiscard]] WorkerPool& pool() noexcept { return pool_; }
    /// @brief Timers and descriptors.
    /// @return See detached_tasks().
    [[nodiscard]] OutsideEvents& events() noexcept { return events_; }
    /// @brief What it was made with.
    /// @return See detached_tasks().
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
    OnMainEnded on_main_ended_;                 // set with main_task_
    sync::Atomic<bool> main_has_ended_{false};  // nobody waits for `main` any more
    sync::Atomic<bool> may_main_return_{false}; // run_main() may
    sync::Atomic<sync::Signal*> waits_until_all_sleep_{nullptr};
    sync::Atomic<bool> has_reported_deadlock_{false};
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_SCHEDULER_HPP
