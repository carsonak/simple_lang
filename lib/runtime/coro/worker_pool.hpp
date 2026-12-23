/// @file
/// @brief How many workers run, which ones sleep, and waking or starting another.
///
/// Purpose: the only place where a worker sleeps or is started, so that "no wakeup is
/// lost" has to be right once.
///
/// How a wakeup cannot be lost: whoever adds a task first adds it and then looks for a
/// free place; whoever goes to sleep first frees its place and then looks at every
/// queue again. All four steps are sequentially consistent, so at least one of the two
/// sees the other.
///
/// Places: as many workers may run as there are usable cores, and one more for each
/// worker that the monitor reports stuck. A worker in a blocking call gives its place
/// up. When it comes back there may be one too many for a moment; it rests at its next
/// turn.
///
/// The watcher: when something outside is awaited (see outside_events.hpp), the first
/// worker without work sleeps there instead of on its own signal. It is woken for work
/// only when nobody else sleeps. Whoever frees a place looks whether somebody watches,
/// so there is always a watcher, or a running worker that will rest later.
///
/// To keep a burst of new tasks from waking everybody, nobody is woken while a woken
/// worker still searches. That is safe because a searcher either finds a task, and then
/// wakes the next one if there is more, or stops searching before its last look at the
/// queues.
///
/// Rejected: a condition variable shared by all. It may wake a thread that waits for
/// something else, and the wakeup is gone.
#ifndef SLANG_RUNTIME_CORO_WORKER_POOL_HPP
#define SLANG_RUNTIME_CORO_WORKER_POOL_HPP

#include "sync_layer.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace slang::rt {

class Worker;
class Scheduler;
class Task;

/// @brief The scheduler's threads. See the head of this file.
class WorkerPool {
public:
    /// @brief Sizes of the pool.
    struct Limits {
        std::uint32_t cores = 1;            ///< workers that run at the same time
        std::size_t most_threads = 0;       ///< 0 for no limit
        std::size_t stack_bytes = 0;        ///< of each worker, 0 for the default
    };

    /// @brief A pool without threads.
    /// @param scheduler Owner; its queues are looked at before anybody sleeps.
    /// @param limits Sizes.
    WorkerPool(Scheduler& scheduler, Limits limits);
    ~WorkerPool();
    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    /// @brief Makes the calling thread a worker, for `main`.
    /// @return The worker; it lives as long as the pool.
    Worker& adopt_this_thread();

    /// @brief Makes sure that a task added just now is taken: wakes or starts a worker
    ///        when one may run and none is searching.
    void work_was_added();

    /// @brief Called by a worker that found nothing.
    ///
    /// Returns when there may be work again, or when is_stopping().
    /// @param worker The calling worker.
    void rest(Worker& worker);

    /// @brief Called by a worker that searched and has found a task, or leaves.
    ///
    /// While somebody searches nobody else is woken, so a worker must never leave
    /// without this: new tasks would lie there unseen.
    /// @param worker The calling worker.
    void end_search(Worker& worker);

    /// @brief Whether more workers run than may, so that the caller should rest.
    /// @return True for a moment after a blocking call or a stuck turn has ended.
    [[nodiscard]] bool is_crowded() const noexcept { return free_places_.load() < 0; }

    /// @brief One more may run: the caller is about to block, or a worker is stuck.
    ///        Sees to it that somebody watches.
    void add_place();
    /// @brief One less may run: the blocking call or the stuck turn is over. The worker
    ///        goes on at once, even if that makes one too many.
    void remove_place();

    /// @brief Lets the monitor sleep while no worker runs, or only stuck ones.
    /// @param signal The monitor's; also woken by others to end the sleep.
    void sleep_until_somebody_runs(sync::Signal& signal);

    /// @brief Wakes @p worker if it sleeps, for a reason other than new work.
    /// @param worker Worker of this pool.
    void wake(Worker& worker);

    /// @brief The calling worker runs no more tasks for now: another one may.
    void thread_leaves();
    /// @brief It runs tasks again.
    void thread_returns();

    /// @brief Whether every worker sleeps, so that only something outside can go on.
    /// @return False while a worker runs, blocks, or is on its way to sleep or to wake.
    [[nodiscard]] bool do_all_sleep()
    {
        const sync::LockScope scope(lock_);
        return count_awake() == 0;
    }

    /// @brief Threads that the pool has started.
    /// @return Their number; the thread of `main` is not one of them.
    [[nodiscard]] std::size_t count_threads();

    /// @brief Calls @p visit for every worker.
    /// @param visit Function of a Worker&, called under the pool's lock.
    template <class Visit>
    void for_each_worker(Visit visit)
    {
        const sync::LockScope scope(lock_);
        for (const auto& worker : workers_)
            visit(*worker);
    }

    /// @brief Finds the thread that runs a task. For reports: the task may stop meanwhile.
    /// @param task The task.
    /// @return As Worker::system_thread(), or 0 when no thread runs it.
    [[nodiscard]] std::int64_t thread_that_runs(const Task& task);

    /// @brief Whether something outside is awaited, and no worker sleeps until it happens.
    /// @return True: look at the events, or let somebody watch.
    [[nodiscard]] bool lacks_watcher() const noexcept;

    /// @brief Whether stop() was called.
    /// @return True once every worker should end.
    [[nodiscard]] bool is_stopping() const noexcept { return stopping_.load(); }
    /// @brief Ends and joins every started worker. They must not be in a blocking call.
    void stop();

private:
    void take_place();
    void start_searching_worker() SLANG_REQUIRES(lock_);
    [[nodiscard]] bool take_out_of_sleepers(Worker& worker) SLANG_REQUIRES(lock_);
    void watch(Worker& worker);
    [[nodiscard]] bool can_call_watcher() const SLANG_REQUIRES(lock_)
    {
        return watcher_.load() != nullptr && !watcher_is_called_;
    }
    void call_watcher() SLANG_REQUIRES(lock_);
    [[nodiscard]] std::size_t count_awake() const SLANG_REQUIRES(lock_)
    {
        const std::size_t asleep = sleepers_.size() + (can_call_watcher() ? 1U : 0U);
        return workers_.size() - asleep - away_;
    }

    Scheduler& scheduler_;
    const Limits limits_;
    sync::Lock lock_;
    std::vector<std::unique_ptr<Worker>> workers_ SLANG_GUARDED_BY(lock_);
    std::vector<Worker*> sleepers_ SLANG_GUARDED_BY(lock_); // last to sleep, first woken
    // Set while a worker is in watch(), so that never two sleep there. The one who calls
    // it also takes its place, as with sleepers_.
    sync::Atomic<Worker*> watcher_{nullptr}; // changed under the lock
    bool watcher_is_called_ SLANG_GUARDED_BY(lock_) = false;
    std::size_t away_ SLANG_GUARDED_BY(lock_) = 0; // by thread_leaves()
    sync::Atomic<std::int64_t> free_places_; // below 0: is_crowded()
    sync::Atomic<std::uint32_t> searching_{0};
    sync::Atomic<bool> stopping_{false};
    sync::Atomic<sync::Signal*> sleeping_monitor_{nullptr};
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_WORKER_POOL_HPP
