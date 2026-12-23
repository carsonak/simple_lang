/// @file
/// @brief What happens to detached tasks once `main` has returned.
///
/// They are cancelled, and the program waits for their destructors, but not forever: a
/// destructor may hang, and a C function cannot be interrupted. Whoever waits is told for
/// what, and how long still. When the time is over the program ends without them. That is
/// said on standard error, never passed over in silence, since what the destructors would
/// have done is missing then.
///
/// A signal that ends programs, such as Ctrl-C, ends the wait too: from the end of `main`
/// on they have their usual effect again (see restore_stop_signals()).
#ifndef SLANG_RUNTIME_CORO_EXIT_WAIT_HPP
#define SLANG_RUNTIME_CORO_EXIT_WAIT_HPP

#include "detached_tasks.hpp"
#include "task.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace slang::rt {

class Scheduler;

/// @brief How much is told about each task. Numbered as in rt_coro.h.
enum class ExitDetail : std::int32_t {
    Count, ///< only how many there are
    List,  ///< where each was started, and what it waits for
    Calls, ///< also the calls that it is in
};

/// @brief How long the end of a program waits for detached tasks.
struct ExitWait {
    /// For ExitWait::longest_ns: as long as it takes.
    static constexpr std::int64_t kNoLimit = std::numeric_limits<std::int64_t>::max();

    std::int64_t longest_ns = 5'000'000'000;      ///< from the end of `main` on
    std::int64_t report_after_ns = 3'000'000'000; ///< with a shorter limit, at the limit
    ExitDetail detail = ExitDetail::List;         ///< how much the report tells
};

/// @brief Cancels the detached tasks, waits for them, and reports those that take long.
/// @param scheduler Scheduler whose `main` has ended.
/// @param wait How long, and what to report.
/// @param main_ended_ns When `main` ended, by sync::now_ns().
/// @return False when some still run. The scheduler must not be destroyed then, and the
///         process has to end without destroying anything that they may use.
[[nodiscard]] bool end_detached_tasks(Scheduler& scheduler, const ExitWait& wait,
                                      std::int64_t main_ended_ns);

/// @brief Describes tasks that have not ended.
/// @param scheduler Scheduler that runs them.
/// @param tasks The tasks.
/// @param detail How much to tell.
/// @return Some lines, each with its end; empty for ExitDetail::Count.
[[nodiscard]] std::string describe_tasks(Scheduler& scheduler,
                                         const std::vector<TaskReference>& tasks,
                                         ExitDetail detail);

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_EXIT_WAIT_HPP
