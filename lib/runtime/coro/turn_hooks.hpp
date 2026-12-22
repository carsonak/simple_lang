/// @file
/// @brief What the rest of the runtime wants to know about threads and turns.
///
/// Purpose: stack checks, call traces and profiles follow a coroutine from thread to
/// thread. The scheduler says here when that happens and knows nothing about them, so it
/// can be tested without them.
#ifndef SLANG_RUNTIME_CORO_TURN_HOOKS_HPP
#define SLANG_RUNTIME_CORO_TURN_HOOKS_HPP

#include "task.hpp"

#include <cstdint>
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
/// @param code Address inside a call.
/// @param function Name of the function if known, for a program without symbols; or null.
/// @return A line as in the trace of a trap, with its end.
[[nodiscard]] std::string describe_place(std::uintptr_t code, const char* function);

/// @brief Writes to standard error, at once.
/// @param text Whole lines.
void print_message(const std::string& text);

/// @brief A task is freed.
/// @param task The task.
void on_task_destroyed(Task& task) noexcept;

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_TURN_HOOKS_HPP
