/// @file
/// @brief Reads from the environment how a program's coroutines are to run.
#ifndef SLANG_RUNTIME_CORO_PROGRAM_SETTINGS_HPP
#define SLANG_RUNTIME_CORO_PROGRAM_SETTINGS_HPP

#include "scheduler.hpp"

namespace slang::rt {

/// @brief Reads `SLANG_WORKERS`, `SLANG_MAX_THREADS`, `SLANG_WORKER_STACK_KB`,
///        `SLANG_NO_MONITOR` and `SLANG_SCHED_SEED`.
/// @return Settings; by default a worker for each processor core that the system lets
///         this process use.
[[nodiscard]] SchedulerSettings read_program_settings();

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_PROGRAM_SETTINGS_HPP
