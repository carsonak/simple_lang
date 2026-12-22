/// @file
/// @brief Waiting for detached tasks at the end of the program, and the reports.

#include "exit_wait.hpp"

#include "deadlock.hpp"
#include "race_view.hpp"
#include "running_calls.hpp"
#include "scheduler.hpp"
#include "turn_hooks.hpp"

#include <algorithm>
#include <cstddef>

namespace slang::rt {

namespace {

/// More would hide the message in front of them.
constexpr std::size_t kMostDescribed = 20;

std::string count_of(std::size_t tasks)
{
    return tasks == 1 ? "1 coroutine has" : std::to_string(tasks) + " coroutines have";
}

std::string seconds_of(std::int64_t ns)
{
    const std::int64_t tenths = ns / 100'000'000;
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " s";
}

/// @brief @p from and @p length later, or never.
std::int64_t later(std::int64_t from, std::int64_t length)
{
    length = std::max<std::int64_t>(length, 0);
    return length >= ExitWait::kNoLimit - from ? ExitWait::kNoLimit : from + length;
}

/// @brief Describes what a task that waits for nothing is doing.
std::string describe_running(Scheduler& scheduler, Task& task, ExitDetail detail)
{
    std::string text = "  still running";
    std::string calls;
    if (detail == ExitDetail::Calls)
        calls = calls_of_thread(scheduler.pool().thread_that_runs(task));
    text += calls.empty() ? "\n" : ":\n" + calls;
    if (const std::uintptr_t started_at = task.private_.started_at)
        text += "  in a coroutine started here:\n" + describe_place({.code = started_at});
    return text;
}

std::string describe_task(Scheduler& scheduler, Task& task, ExitDetail detail)
{
    std::string text;
    Task* last = &task;
    const std::vector<WaitLink> links = follow_waits(task);
    for (const WaitLink& link : links) {
        text += describe(link, detail == ExitDetail::Calls);
        last = link.holder.get();
    }
    // What the others wait for in the end may be a task that runs.
    const bool is_in_circle = std::ranges::any_of(
        links, [&](const WaitLink& link) { return link.waiter.get() == last; });
    if (last != nullptr && !is_in_circle)
        text += describe_running(scheduler, *last, detail);
    return text;
}

} // namespace

std::string describe_tasks(Scheduler& scheduler, const std::vector<TaskReference>& tasks,
                           ExitDetail detail)
{
    std::string text;
    if (detail == ExitDetail::Count)
        return text;
    const std::size_t shown = std::min(tasks.size(), kMostDescribed);
    for (std::size_t i = 0; i < shown; ++i)
        text += describe_task(scheduler, *tasks[i], detail);
    if (shown < tasks.size())
        text += "  and " + std::to_string(tasks.size() - shown) + " more\n";
    return text;
}

bool end_detached_tasks(Scheduler& scheduler, const ExitWait& wait,
                        std::int64_t main_ended_ns)
{
    DetachedTasks& tasks = scheduler.detached_tasks();
    const std::int64_t end = later(main_ended_ns, wait.longest_ns);
    const std::int64_t report = std::min(end, later(main_ended_ns, wait.report_after_ns));
    tasks.cancel_all();
    if (tasks.wait_until_none(report)) {
        comes_after(&tasks);
        return true;
    }

    const auto say = [&](const std::string& what, ExitDetail detail) {
        const std::vector<TaskReference> left = tasks.list();
        if (!left.empty()) // the last one may have ended just now
            print_message("slang: main has returned, but " + count_of(left.size()) +
                          " not ended" + what + "\n" +
                          describe_tasks(scheduler, left, detail));
    };
    if (report < end) {
        say(end == ExitWait::kNoLimit
                ? "; waiting for as long as it takes, Ctrl-C ends the program"
                : "; waiting until " + seconds_of(wait.longest_ns) + " are over",
            wait.detail);
        if (tasks.wait_until_none(end)) {
            comes_after(&tasks);
            return true;
        }
    }
    say(" after " + seconds_of(wait.longest_ns) +
            "; the program ends without waiting for their destructors",
        report < end ? ExitDetail::Count : wait.detail);
    return tasks.list().empty();
}

} // namespace slang::rt
