/// @file
/// @brief What `m.lock()` does, for scenarios of the simulator.
#ifndef SLANG_TESTS_RUNTIME_CORO_TAKE_MUTEX_HPP
#define SLANG_TESTS_RUNTIME_CORO_TAKE_MUTEX_HPP

#include "coroutine_fixture.hpp"
#include "mutex.hpp"

#include <cstdint>

namespace slang::rt::test {

/// @brief Takes a mutex via the fast atomic path first, then waiting as often as need be.
/// @param mutex The mutex.
/// @param has_it Set to whether the caller has it, which it does unless it was cancelled.
inline TestCoroutine take_mutex(Mutex& mutex, bool& has_it) {
  if (mutex.try_acquire_fast()) {
    has_it = true;
    co_return;
  }
  std::int64_t waits_since = 0;
  do
    has_it = co_await run_operation<LockOperation>(&waits_since, &mutex, waits_since);
  while (has_it && waits_since != 0);
}

} // namespace slang::rt::test

#endif // SLANG_TESTS_RUNTIME_CORO_TAKE_MUTEX_HPP
