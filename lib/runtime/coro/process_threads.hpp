/// @file
/// @brief How many threads the process has, also those that the runtime did not start.
#ifndef SLANG_RUNTIME_CORO_PROCESS_THREADS_HPP
#define SLANG_RUNTIME_CORO_PROCESS_THREADS_HPP

#include <cstddef>

namespace slang::rt {

/// @brief Asks the system. Slow; only for a program that is about to be stopped.
/// @return The number of threads without those of a sanitizer, or 0 when it is not known.
[[nodiscard]] std::size_t count_process_threads();

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_PROCESS_THREADS_HPP
