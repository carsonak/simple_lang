/// @file
/// @brief The calls that another thread is in, for a report.
///
/// The thread is interrupted by a signal and writes them down itself. A call of the system that it
/// is in may end early because of that. So this is only for a program that is about to end, and
/// only when somebody has asked for so much detail.
#ifndef SLANG_RUNTIME_CORO_RUNNING_CALLS_HPP
#define SLANG_RUNTIME_CORO_RUNNING_CALLS_HPP

#include <cstdint>
#include <string>

namespace slang::rt {

/// @brief The system's number of the calling thread.
/// @return Never 0.
[[nodiscard]] std::int64_t number_of_this_thread() noexcept;

/// @brief Asks a thread for its calls. One thread at a time may ask.
/// @param thread As number_of_this_thread() gives it, or 0 for none.
/// @return Lines as in the trace of a trap, most recent call first; empty when the thread does not
///         answer within a tenth of a second.
[[nodiscard]] std::string calls_of_thread(std::int64_t thread);

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_RUNNING_CALLS_HPP
