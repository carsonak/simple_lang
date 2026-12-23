/// @file
/// @brief Counts threads in `/proc`.

#include "process_threads.hpp"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <system_error>

// Used only below, and defined once for each kind of compiler.
/// @cond
#if defined(__SANITIZE_THREAD__) // GCC
#define SLANG_HAS_THREAD_SANITIZER 1
#elif defined(__has_feature)
#define SLANG_HAS_THREAD_SANITIZER __has_feature(thread_sanitizer)
#else
#define SLANG_HAS_THREAD_SANITIZER 0
#endif
/// @endcond

namespace slang::rt {

std::size_t count_process_threads() {
#if defined(__linux__)
  std::error_code error;
  const std::filesystem::directory_iterator threads("/proc/self/task", error);
  if (error)
    return 0;
  const auto count = static_cast<std::size_t>(
      std::distance(begin(threads), std::filesystem::directory_iterator()));
#if SLANG_HAS_THREAD_SANITIZER
  // It has a thread of its own, but only once the program has started one.
  return count > 1 ? count - 1 : count;
#else
  return count;
#endif
#else
  return 0;
#endif
}

} // namespace slang::rt
