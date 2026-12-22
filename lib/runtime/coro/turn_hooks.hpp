/// @file
/// @brief What the rest of the runtime wants to know about threads and turns.
///
/// Purpose: stack checks, call traces and profiles follow a coroutine from thread to
/// thread. The scheduler says here when that happens and knows nothing about them, so it
/// can be tested without them.
#ifndef SLANG_RUNTIME_CORO_TURN_HOOKS_HPP
#define SLANG_RUNTIME_CORO_TURN_HOOKS_HPP

#include "../call_place.hpp"

#include "task.hpp"

#include <cstddef>
#include <span>
#include <string>

namespace slang::rt {

/// @brief A thread of the pool has begun; called on it.
void on_worker_thread_began();

/// @brief The calling thread is about to run a task.
/// @param task The task.
void on_turn_begins(Task& task) noexcept;

/// @brief The calling thread has stopped running a task, and still owns it.
/// @param task Task given to on_turn_begins().
void on_turn_ends(Task& task) noexcept;

/// @brief A task was started with `cor`.
void on_task_started() noexcept;

/// @brief A task goes back to its queue.
void on_task_yields() noexcept;

/// @brief Says where in the program something is, for a report.
/// @param place The call.
/// @return A line as in the trace of a trap, with its end.
[[nodiscard]] std::string describe_place(const CallPlace& place);

/// @brief The calls on the stack of the calling thread, those of the runtime included.
/// @param room Where they go, most recent call first.
/// @return How many there are.
[[nodiscard]] std::size_t
capture_calls_of_this_thread(std::span<CallPlace> room) noexcept;

/// @brief Describes calls of capture_calls_of_this_thread().
/// @param calls The calls.
/// @return A line for each that is part of the program.
[[nodiscard]] std::string describe_stack(std::span<const CallPlace> calls);

/// @brief Writes to standard error, at once.
/// @param text Whole lines.
void print_message(const std::string& text);

/// @brief A task is freed.
/// @param task The task.
void on_task_destroyed(Task& task) noexcept;

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_TURN_HOOKS_HPP
