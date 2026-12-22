/// @file
/// @brief The calls that a coroutine is in, out of its frames.
///
/// Only the innermost function of a coroutine is on a thread's stack, and none while it
/// waits. Each frame knows which one called it, and from which line.
#ifndef SLANG_RUNTIME_CORO_CALL_PLACES_HPP
#define SLANG_RUNTIME_CORO_CALL_PLACES_HPP

#include "../call_place.hpp"

#include "task.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace slang::rt {

/// More of a single coroutine's calls would hide the rest of a report.
inline constexpr std::size_t kMostCalls = 64;

/// @brief The functions that wait for @p innermost to return. Safe in a signal handler.
///
/// The frames have to stay meanwhile: call it on the thread that runs the task, or while
/// the task is kept from going on.
/// @param innermost Frame of the function that runs or waits.
/// @param room Where they go, innermost first.
/// @return How many there are.
[[nodiscard]] std::size_t callers_of(const FrameHeader& innermost,
                                     std::span<CallPlace> room) noexcept;

/// @brief The calls that led to an operation of the running coroutine or thread.
/// @param operation Code address of the operation; unused in a thread, whose stack has it.
/// @return Innermost first.
[[nodiscard]] std::vector<CallPlace> calls_that_led_here(std::uintptr_t operation);

/// @brief Describes calls for a report.
/// @param calls Innermost first.
/// @return A line for each.
[[nodiscard]] std::string describe_places(std::span<const CallPlace> calls);

/// @brief How many calls tell a reader where he is: up to the first one that is not
///        inside the standard library.
/// @param calls Innermost first.
/// @return Their number.
[[nodiscard]] std::size_t count_until_program(std::span<const CallPlace> calls) noexcept;

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_CALL_PLACES_HPP
