/// @file
/// @brief The tasks that nobody waits for, so that the end of the program can.
///
/// Purpose: every other task is waited for by whoever holds its handle. Detached ones
/// are listed here, and are cancelled and waited for after `main` has returned, so that
/// their destructors run and what they wrote is not cut off.
///
/// Locks: a task's lock may be held when this one is taken, never the other way round.
#ifndef SLANG_RUNTIME_CORO_DETACHED_TASKS_HPP
#define SLANG_RUNTIME_CORO_DETACHED_TASKS_HPP

#include "sync_layer.hpp"
#include "task.hpp"

#include <cstdint>
#include <vector>

namespace slang::rt {

/// @brief List of the detached tasks that still run. See the head of this file.
class DetachedTasks {
public:
    /// @brief Adds a task. Called by Task::detach() under the task's lock.
    /// @param task Task that is not done.
    /// @return False when the program ends already, so that the task has to be cancelled.
    [[nodiscard]] bool add(Task& task) SLANG_EXCLUDES(lock_);

    /// @brief Takes out a task that is done, while it still has a reference to itself.
    /// @param task Task given to add().
    void remove(Task& task) SLANG_EXCLUDES(lock_);

    /// @brief Cancels all, also those that are detached from now on.
    void cancel_all() SLANG_EXCLUDES(lock_);
    /// @brief Waits until there are none. For one thread at a time.
    /// @param deadline_ns When to give up, by sync::now_ns().
    /// @return Whether all have ended.
    [[nodiscard]] bool wait_until_none(std::int64_t deadline_ns) SLANG_EXCLUDES(lock_);

    /// @brief The tasks that are in the list now.
    /// @return With a reference each, since they may end at any moment.
    [[nodiscard]] std::vector<TaskReference> list() SLANG_EXCLUDES(lock_);

private:
    sync::Lock lock_;
    Task* first_ SLANG_GUARDED_BY(lock_) = nullptr;
    bool program_ends_ SLANG_GUARDED_BY(lock_) = false;
    sync::Signal* waiting_ SLANG_GUARDED_BY(lock_) = nullptr;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_DETACHED_TASKS_HPP
