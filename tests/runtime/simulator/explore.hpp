/// @file
/// @brief Runs a scenario under many orderings of its threads. The only header that a
///        file of scenarios needs besides the runtime's own.
///
///     namespace { // Here, not outside: the C library has a function named sync
///     namespace sim = slang::rt::sim;
///     namespace sync = slang::rt::sync;
///     }
///     TEST_CASE("a wake that comes first is not lost") {
///         sim::explore("wake before sleep", {}, [] {
///             sync::Signal signal;
///             bool woken = false;
///             sim::run_together([&] { woken = signal.sleep_until(sync::now_ns() + 100); },
///                               [&] { signal.wake(); });
///             SIM_CHECK(woken);
///         });
///     }
///
/// Rules for a scenario:
///  - It makes everything it uses anew: what outlives a run changes the next one.
///  - It does the same thing for the same decisions. Random numbers come from choose(),
///    time from the threading layer. Addresses of heap memory differ between runs, so
///    objects that code orders by address belong into one struct or array.
///  - It joins every thread that it starts, and checks with SIM_CHECK, not with REQUIRE,
///    which knows nothing about threads or how to repeat a run.
///
/// Not found here: wrong memory orders and races on plain variables (ThreadSanitizer),
/// and bugs that need more threads, preemptions or time than the scenario has.
///
/// To repeat a run that failed, set `SLANG_SIM_REPLAY` to the text that was printed and
/// start the same test. Every other scenario is then skipped, and says so.
#ifndef SLANG_TESTS_SIMULATOR_EXPLORE_HPP
#define SLANG_TESTS_SIMULATOR_EXPLORE_HPP

#include "finding.hpp"
#include "simulated_sync.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

namespace slang::rt::sim {

/// @brief How long to search. The defaults suit a scenario of two or three threads with
///        a few dozen operations, and take well under a second.
struct Options {
    /// Most runs of the exhaustive search; 0 turns it off. Reaching it is reported.
    std::uint32_t max_exhaustive_runs = 20'000;
    /// Most preemptions in one run of the exhaustive search.
    std::uint32_t max_preemptions = 2;
    /// Runs with random orderings; 0 turns them off.
    std::uint32_t random_runs = 2'000;
    /// Most changes of priority in one random run.
    std::uint32_t max_change_points = 3;
    /// Seed of the first random run; the others count up from it.
    std::uint64_t first_seed = 1;
    /// A run with more operations counts as one that never ends.
    std::uint32_t max_steps = 10'000;
};

/// @brief What one strategy did.
struct SearchResult {
    std::uint64_t runs = 0;  ///< How often the scenario ran.
    std::uint64_t steps = 0; ///< Operations in all runs.
    double seconds = 0;      ///< Time that the runs took.
};

/// @brief What came out of a search.
struct Report {
    std::optional<Finding> finding; ///< The first bug.
    /// Value for `SLANG_SIM_REPLAY` that repeats the run with the finding.
    std::string replay;
    SearchResult exhaustive; ///< Runs of the exhaustive search.
    SearchResult random;     ///< Runs with random orderings.
    /// Whether the exhaustive search saw every ordering within its bound.
    bool is_complete = false;
};

/// @brief Searches for a bug, prints one line about the search, and fails the Catch2
///        test if there is one. Called inside a test case.
/// @param scenario Name, unique in the test program.
/// @param options How long to search.
/// @param body The scenario. Runs as thread 0, once for each ordering.
/// @return What came out, for tests that insist on a complete search.
Report explore(std::string_view scenario, const Options& options,
               const std::function<void()>& body);

/// @brief The same without failing the test, for tests that expect a bug.
/// @param scenario Name, unique in the test program.
/// @param options How long to search.
/// @param body The scenario.
/// @return What came out.
Report search(std::string_view scenario, const Options& options,
              const std::function<void()>& body);

/// @brief Takes a decision from the same source as the ordering: random, or each
///        alternative in turn. For scenarios and code under test.
/// @param alternatives How many there are.
/// @return A number below @p alternatives; 0 outside of a scenario.
std::uint32_t choose(std::uint32_t alternatives);

/// @brief Stands for work that takes time: the calling thread goes on when that has
///        passed. Two threads that end at the same moment go on in any order, which is
///        how a wake and a deadline are made to meet.
/// @param nanoseconds Length of the work.
void let_time_pass(std::int64_t nanoseconds);

/// @brief Runs each function on a thread of its own and joins them all.
/// @tparam Functions Callable without arguments.
/// @param functions What to run. They live until all have ended.
template <class... Functions>
void run_together(Functions... functions)
{
    std::array<sync::Thread, sizeof...(Functions)> threads;
    std::size_t started = 0;
    const auto start = [&](auto& function) {
        using Function = std::remove_reference_t<decltype(function)>;
        // Cannot fail: simulated threads always start
        (void)threads[started++].start(
            [](void* argument) { (*static_cast<Function*>(argument))(); }, &function, 0);
    };
    (start(functions), ...);
    for (sync::Thread& thread : threads)
        thread.join();
}

/// @brief Ends the run with a finding. Called through SIM_CHECK.
/// @param condition Text of the condition.
/// @param file Where it stands.
/// @param line Where it stands.
[[noreturn]] void check_failed(const char* condition, const char* file, int line);

} // namespace slang::rt::sim

/// @brief Ends the run and reports how to repeat it unless the condition holds. For
///        scenarios and simulated code, on any of its threads.
#define SIM_CHECK(...)                                                                    \
    (static_cast<bool>(__VA_ARGS__)                                                       \
         ? static_cast<void>(0)                                                           \
         : ::slang::rt::sim::check_failed(#__VA_ARGS__, __FILE__, __LINE__))

#endif // SLANG_TESTS_SIMULATOR_EXPLORE_HPP
