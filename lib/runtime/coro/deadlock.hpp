/// @file
/// @brief Finds coroutines that wait forever, and stops the program with a report.
///
/// Two ways to find them:
///  - **A circle**: whoever starts to wait for a lock or a task follows who holds it, what that one
///    waits for, and so on. When this leads back, nobody in the circle can go on, however busy the
///    rest of the program is.
///  - **Nobody left**: the last worker that goes to sleep asks whether anything outside is awaited.
///    If not, and `main` has not ended, nothing can ever wake anybody. A program without coroutines
///    has no workers; there the thread asks before it sleeps.
///
/// Neither sees everything: a thread that blocks in a plain function counts as busy, and a circle
/// through channels shows only once nobody is left. The second one stays silent while the process
/// has threads that the runtime does not know, as those of a C library: they may wake a coroutine
/// later.
///
/// Locks: a task's lock may be held when the one of a Mutex or RwLock is taken, never the other way
/// round. That keeps what a task waits for alive while it is looked at.
#ifndef SLANG_RUNTIME_CORO_DEADLOCK_HPP
#define SLANG_RUNTIME_CORO_DEADLOCK_HPP

#include "task.hpp"
#include "wait_reason.hpp"
#include "wait_record.hpp"

#include <string>
#include <vector>

namespace slang::rt {

/// @brief One step on the way from a task to whom it waits for in the end.
struct WaitLink {
  TaskReference waiter;                ///< who waits
  WaitReason reason;                   ///< for what, and where
  const char* function_name = nullptr; ///< innermost function of the waiter
  TaskReference holder;                ///< who can end the wait; null when nobody knows
};

/// @brief Follows a task's wait from holder to holder.
/// @param first Task to begin with; the caller has a reference.
/// @return One link for each task that waits. Empty when @p first does not. The holder of the last
///         one runs, or is a task that is in the list already, or is unknown.
[[nodiscard]] std::vector<WaitLink> follow_waits(Task& first);

/// @brief Describes one waiting task.
/// @param link The task, as follow_waits() has found it.
/// @param with_callers Whether to name all its functions, not only those from the one that waits to
///        the first outside of the standard library.
/// @return Some lines, each with its end.
[[nodiscard]] std::string describe(const WaitLink& link, bool with_callers);

/// @brief Stops the program when a task that begins to wait waits for itself in the end.
/// @param task The running task; its wait has begun, and it holds no lock of the runtime.
void stop_if_in_circle(Task& task);

/// @brief Stops the program because nobody can go on.
/// @param first_tasks Tasks from which the others are found, `main` first.
void stop_because_all_wait(const std::vector<TaskReference>& first_tasks);

/// @brief Stops a program that has started no coroutine, when its only thread begins to wait for
///        something that another one would have to do.
/// @param record The wait, which others can reach already.
/// @param kind What it waits for; not for a time or for input.
void stop_if_only_thread_waits(const WaitRecord& record, WaitKind kind);

/// @brief Stops a test that has ended while tasks that it has detached wait forever.
/// @param tasks Those tasks.
void stop_because_left_behind(const std::vector<TaskReference>& tasks);

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_DEADLOCK_HPP
