/// @file
/// @brief One set of tests for everything that a coroutine can wait for.
///
/// Purpose: every wait has the same races: the thing gets ready before, while and after the waiter
/// stops, and a cancel comes at any of these moments. Instead of testing them anew for channels,
/// locks, timers and sockets, describe the source:
///
///     struct ReceiveSource {
///         using Operation = ReceiveOperation;
///         using Result = std::int32_t;
///         static constexpr bool kTakesIt = true;  // one waiter uses the thing up
///         auto arguments();                       // for Operation::start()
///         void make_ready();                      // once; must not wait
///         bool is_ready();                        // could another one have it now?
///     };
///     TEST_CASE("receive") { check_wait_source<ReceiveSource>("receive"); }
///
/// **Whoever adds an operation derived from WaitOperation adds it to test_wait_sources.cpp**, and
/// is then done with testing how it works together with the scheduler and with cancelling.
///
/// The simulator itself reports lost wakeups (nobody can go on), memory used after it was freed (in
/// builds with AddressSanitizer), and locks that are destroyed while held.
#ifndef SLANG_TESTS_RUNTIME_CORO_WAIT_SOURCE_CHECK_HPP
#define SLANG_TESTS_RUNTIME_CORO_WAIT_SOURCE_CHECK_HPP

#include "coroutine_fixture.hpp"
#include "explore.hpp"
#include "scheduler_alone.hpp"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <tuple>

namespace slang::rt::test {

/// @brief How long to search in scenarios with a whole scheduler, which take some hundred steps.
///
/// The same orderings each time, so that a failure comes back. A second search is only worth its
/// time with others: `SLANG_SIM_SEED_OFFSET=<n>` leaves out the exhaustive part, which would find
/// the same again, and shifts the seeds of the random one.
/// @return Options for sim::explore().
inline sim::Options scheduler_search() {
  constexpr std::uint32_t kRandomRuns = 5'000;
  const char* const text = std::getenv("SLANG_SIM_SEED_OFFSET");
  const std::uint64_t offset = text == nullptr ? 0 : std::strtoull(text, nullptr, 10);
  if (offset != 0)
    return {.max_exhaustive_runs = 0, .random_runs = kRandomRuns, .first_seed = 1 + offset};
  return {.max_exhaustive_runs = 60'000, .random_runs = kRandomRuns};
}

/// @brief A scheduler for scenarios.
/// @param cores Workers that run at the same time.
/// @return Settings without a monitor, whose thread would only make the search longer.
inline SchedulerSettings simulated_workers(std::uint32_t cores) {
  return {.limits = {.cores = cores}, .has_monitor = false};
}

/// @brief Waits for a source and tells how it ended.
/// @tparam Source See the head of this file.
/// @param source The source.
/// @param has_it Set when the wait ended normally; stays as it is when cancelled.
template <class Source> TestCoroutine wait_for(Source& source, bool& has_it) {
  typename Source::Result result{};
  auto wait = std::apply(
      [&](auto... arguments) {
        return run_operation<typename Source::Operation>(&result, arguments...);
      },
      source.arguments());
  has_it = co_await wait;
}

/// @brief Makes a source ready from another task.
/// @tparam Source See the head of this file.
/// @param source The source.
template <class Source> TestCoroutine make_it_ready(Source& source) {
  source.make_ready();
  co_return;
}

/// @brief The thing got ready before anybody waits.
/// @tparam Source See the head of this file.
template <class Source> TestCoroutine ready_before() {
  Source source;
  source.make_ready();
  bool has_it = false;
  co_await wait_for(source, has_it);
  SIM_CHECK(has_it);
  SIM_CHECK(source.is_ready() != Source::kTakesIt);
}

/// @brief The thing gets ready while a task begins to wait.
/// @tparam Source See the head of this file.
template <class Source> TestCoroutine ready_meanwhile() {
  Source source;
  bool has_it = false;
  Task* const waiter = spawn(wait_for(source, has_it));
  source.make_ready();
  (void)co_await join(waiter);
  SIM_CHECK(has_it);
  SIM_CHECK(source.is_ready() != Source::kTakesIt);
}

/// @brief A cancel and the thing getting ready meet. Either the waiter has it, or it is there for
///        the next one; it must neither get lost nor be given twice.
/// @tparam Source See the head of this file.
template <class Source> TestCoroutine cancelled_meanwhile() {
  Source source;
  bool has_it = false;
  Task* const waiter = spawn(wait_for(source, has_it));
  Task* const other = spawn(make_it_ready(source));
  (void)co_await cancel_and_drop(waiter);
  (void)co_await join(other);
  SIM_CHECK(source.is_ready() != (has_it && Source::kTakesIt));
}

/// @brief A cancel ends a wait for something that never gets ready.
/// @tparam Source See the head of this file.
template <class Source> TestCoroutine cancelled_forever() {
  Source source;
  bool has_it = false;
  Task* const waiter = spawn(wait_for(source, has_it));
  (void)co_await cancel_and_drop(waiter);
  SIM_CHECK(!has_it);
  source.make_ready(); // finds no waiter that is gone
  SIM_CHECK(source.is_ready());
}

/// @brief Tries all of the above, and waiting on a plain thread, in many orderings.
/// @tparam Source See the head of this file.
/// @param name Name of the source, unique in the test program.
template <class Source> void check_wait_source(const std::string& name) {
  sim::explore(name + ": ready before", scheduler_search(),
               [] { run_program(simulated_workers(1), [] { return ready_before<Source>(); }); });
  sim::explore(name + ": ready meanwhile", scheduler_search(),
               [] { run_program(simulated_workers(2), [] { return ready_meanwhile<Source>(); }); });
  sim::explore(name + ": cancelled meanwhile", scheduler_search(), [] {
    run_program(simulated_workers(2), [] { return cancelled_meanwhile<Source>(); });
  });
  sim::explore(name + ": cancelled forever", scheduler_search(), [] {
    run_program(simulated_workers(2), [] { return cancelled_forever<Source>(); });
  });
  sim::explore(name + ": on a plain thread", {}, [] {
    Source source;
    g_process_threads = 2;
    sim::run_together(
        [&] {
          std::apply(
              [](auto... arguments) {
                (void)run_in_thread<typename Source::Operation, typename Source::Result>(
                    arguments...);
              },
              source.arguments());
        },
        [&] {
          source.make_ready();
          g_process_threads = 1; // it ends, and the other one is no deadlock
        });
    g_process_threads = 0;
    SIM_CHECK(source.is_ready() != Source::kTakesIt);
  });
}

} // namespace slang::rt::test

#endif // SLANG_TESTS_RUNTIME_CORO_WAIT_SOURCE_CHECK_HPP
