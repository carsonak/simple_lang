/// @file
/// @brief Tasks that can run now.
///
/// Purpose: a queue with a small lock that any thread may use. The scheduler has one
/// for each core ("lanes", where a worker finds its own recent work first) and one
/// shared by all.
///
/// What always holds: a task in a queue can be taken by every worker. No worker keeps
/// a task to itself, and a lane belongs to nobody, so a thread that blocks or is stuck
/// leaves nothing behind that would have to be handed over.
///
/// The tasks are linked through Task::next_in_queue, so a queue never fills up and
/// adding a task allocates nothing.
///
/// Rejected: a private slot for the next task (a task in it is lost to the others while
/// its worker is busy), and lock-free rings (see the design page: to be measured first).
#ifndef SLANG_RUNTIME_CORO_READY_QUEUE_HPP
#define SLANG_RUNTIME_CORO_READY_QUEUE_HPP

#include "sync_layer.hpp"
#include "task.hpp"

#include <cstddef>
#include <cstdint>

namespace slang::rt {

/// @brief One queue of ready tasks. See the head of this file.
class alignas(64) ReadyQueue {
public:
    /// @brief Adds a task behind all others.
    /// @param task Task that is `Queued` and in no queue.
    void add_last(Task& task) SLANG_EXCLUDES(lock_);

    /// @brief Makes @p task the next one. The one that was next goes to the end.
    /// @param task Task that is `Queued` and in no queue.
    void add_next(Task& task) SLANG_EXCLUDES(lock_);

    /// @brief Takes the next task; after a few "next" ones in a row the oldest, so that
    ///        two tasks waking each other cannot keep the others out.
    /// @return A task, or null when the queue is empty.
    [[nodiscard]] Task* take() SLANG_EXCLUDES(lock_);

    /// @brief Moves the older half of the tasks to @p destination.
    /// @param destination Queue of the thief.
    /// @return One of them for the thief to run, or null when there was none.
    [[nodiscard]] Task* steal_half_into(ReadyQueue& destination) SLANG_EXCLUDES(lock_);

    /// @brief Whether there are tasks, without taking the lock.
    ///
    /// Sequentially consistent with adding a task: a thread that announces its sleep
    /// and then sees an empty queue is seen by whoever adds a task later.
    /// @return True when at least one task is in it.
    [[nodiscard]] bool has_tasks() const noexcept { return count_.load() > 0; }

private:
    /// How often in a row add_next() may pass the tasks that wait longer.
    static constexpr std::uint32_t kMostNextInARow = 3;
    /// Most tasks moved at once, which bounds how long the lock is held.
    static constexpr std::size_t kMostStolen = 128;

    void append(Task& task) SLANG_REQUIRES(lock_);
    Task* pop_oldest() SLANG_REQUIRES(lock_);

    sync::Lock lock_;
    Task* next_ SLANG_GUARDED_BY(lock_) = nullptr;
    Task* oldest_ SLANG_GUARDED_BY(lock_) = nullptr;
    Task* newest_ SLANG_GUARDED_BY(lock_) = nullptr;
    std::uint32_t next_in_a_row_ SLANG_GUARDED_BY(lock_) = 0;
    sync::Atomic<std::size_t> count_{0}; // changed under the lock, read without it
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_READY_QUEUE_HPP
