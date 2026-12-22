/// @file
/// @brief How many processor cores this process may use.
#ifndef SLANG_RUNTIME_CORO_USABLE_CORES_HPP
#define SLANG_RUNTIME_CORO_USABLE_CORES_HPP

#include <cstdint>

namespace slang::rt {

/// @brief Counts the cores that the system lets this process use at the same time.
///
/// On Linux that is less than the machine has when a set of cores was chosen for the
/// process, or when its control group pays for fewer (`docker run --cpus`).
/// @return At least 1.
[[nodiscard]] std::uint32_t usable_cores();

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_USABLE_CORES_HPP
