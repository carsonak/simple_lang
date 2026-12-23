/// @file
/// @brief The one scheduler of a running program: made by the first task, gone at the end.
///
/// A program that starts no coroutine never makes one, and so starts no thread.
#ifndef SLANG_RUNTIME_CORO_PROGRAM_HPP
#define SLANG_RUNTIME_CORO_PROGRAM_HPP

#include "exit_wait.hpp"
#include "scheduler.hpp"
#include "task.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief The program's scheduler, made on the first call. Any thread may call it.
/// @return The scheduler.
[[nodiscard]] Scheduler& program_scheduler();

/// @brief Runs `main` as a task on the calling thread, until it has ended.
///
/// `main` may end on another thread while this one is busy with a detached task. The wait of
/// end_program() then takes place over there, and when that is in vain the process ends.
/// @param first_frame Frame of `main`, which has not begun.
/// @param status_of Makes the exit status out of the result, once, when `main` has ended.
/// @param result Where `main` puts its result.
/// @return The status.
std::int64_t run_main_task(FrameHeader& first_frame, std::int64_t (*status_of)(void* result),
                           void* result);

/// @brief Sets how the end of the program waits. The environment wins over it.
/// @param wait How long, and what to report.
void set_exit_wait(const ExitWait& wait);

/// @brief Called when `main` has returned: cancels detached tasks, waits for them as exit_wait.hpp
///        says, and ends the threads. A later task starts anew.
///
/// A test stops with RT0027 when it leaves tasks behind that wait forever or do not end.
/// @return False when some tasks did not stop in time, also when called again. Their threads still
///         run, so the process has to end with end_this_process().
[[nodiscard]] bool end_program();

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_PROGRAM_HPP
