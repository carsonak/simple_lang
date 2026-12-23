/// @file
/// @brief How many processor cores this process may use.
#ifndef SLANG_RUNTIME_CORO_USABLE_CORES_HPP
#define SLANG_RUNTIME_CORO_USABLE_CORES_HPP

#include <cstdint>

#if defined(__linux__)
#include <cstddef>
#include <optional>
#include <sched.h>
#endif

namespace slang::rt {

/// @brief Counts the cores that the system lets this process use at the same time.
///
/// On Linux that is less than the machine has when a set of cores was chosen for the process, or
/// when its control group pays for fewer (`docker run --cpus`).
/// @return At least 1.
[[nodiscard]] std::uint32_t usable_cores();

#if defined(__linux__)
/// Signature of the system's `sched_getaffinity`, so that a test can stand in for a large machine.
using AffinityQuery = int (*)(pid_t process, std::size_t bytes, cpu_set_t* allowed);

/// @brief Counts the cores that were chosen for this process, on a machine of any size.
///
/// A single `cpu_set_t` has room for 1024 cores, and the system refuses it on a larger machine.
/// @param query `sched_getaffinity`, or a stand-in.
/// @return How many, or nothing when the system does not tell.
[[nodiscard]] std::optional<std::uint32_t> count_allowed_cores(AffinityQuery query);
#endif

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_USABLE_CORES_HPP
