/// @file
/// @brief The one scheduler of a running program: made by the first task, gone at the end.
///
/// A program that starts no coroutine never makes one, and so starts no thread.
#ifndef SLANG_RUNTIME_CORO_PROGRAM_HPP
#define SLANG_RUNTIME_CORO_PROGRAM_HPP

#include "scheduler.hpp"
#include "task.hpp"

namespace slang::rt {

/// How long the end of a program waits for detached tasks that do not stop. A plain
/// function cannot be interrupted, and a program must end all the same.
inline constexpr std::int64_t kLongestGoodbyeNs = 1'000'000'000;

/// @brief The program's scheduler, made on the first call. Any thread may call it.
/// @return The scheduler.
[[nodiscard]] Scheduler& program_scheduler();

/// @brief Runs `main` as a task on the calling thread, until it has ended.
/// @param first_frame Frame of `main`, which has not begun.
void run_main_task(FrameHeader& first_frame);

/// @brief Called when `main` has returned: cancels detached tasks, waits for them, and
///        ends the threads. A later task starts anew.
/// @return False when some tasks did not stop in time. Their threads still run, so the
///         program must end without freeing what they may use.
[[nodiscard]] bool end_program();

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_PROGRAM_HPP
