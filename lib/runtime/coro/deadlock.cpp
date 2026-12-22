/// @file
/// @brief Following waits from task to task, and the reports.

#include "deadlock.hpp"

#include "call_places.hpp"
#include "mutex.hpp"
#include "process_threads.hpp"
#include "race_view.hpp"
#include "rw_lock.hpp"
#include "scheduler.hpp"
#include "turn_hooks.hpp"

#include "slang/runtime/rt_panic.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <utility>

namespace slang::rt {

namespace {

constexpr const char* kAllWait =
    "every coroutine waits, and nothing is left that could wake one";

/// @brief Who can end a wait. Called under the lock of the task that waits, which keeps
///        the thing alive.
TaskReference holder_of(const WaitReason& reason)
{
    switch (reason.kind) {
    case WaitKind::Task: // the waiter has its handle
        return TaskReference(*static_cast<Task*>(const_cast<void*>(reason.thing)));
    case WaitKind::Mutex:
        return static_cast<const Mutex*>(reason.thing)->holding_task();
    case WaitKind::RwLock:
        return static_cast<const RwLock*>(reason.thing)->writing_task();
    default:
        return {};
    }
}

const char* name_of(WaitKind kind)
{
    switch (kind) {
    case WaitKind::Task:
        return "another coroutine";
    case WaitKind::TaskForAWhile:
        return "another coroutine, for a while";
    case WaitKind::AnyTask:
        return "the first of several coroutines";
    case WaitKind::Send:
        return "somebody who receives from a channel";
    case WaitKind::Receive:
        return "somebody who sends on a channel";
    case WaitKind::Select:
        return "one of the channels of a select";
    case WaitKind::Mutex:
        return "a Mutex";
    case WaitKind::RwLock:
        return "a RwLock";
    case WaitKind::Semaphore:
        return "a Semaphore";
    case WaitKind::WaitGroup:
        return "a WaitGroup";
    case WaitKind::Time:
        return "a time";
    case WaitKind::Descriptor:
        return "input or output";
    }
    return "something";
}

/// @brief The same after a message that does not end its line, without the last line's end.
std::string describe_below(const WaitLink& link)
{
    std::string text = "\n" + describe(link, false);
    text.pop_back();
    return text;
}

/// @brief The calls that a waiting task is in.
/// @param link The task.
/// @return Innermost first; only that one when the task goes on by now.
std::vector<CallPlace> calls_of(const WaitLink& link)
{
    std::vector<CallPlace> calls(1 + kMostCalls);
    calls.front() = {.code = link.reason.place, .function = link.function_name};
    std::size_t callers = 0;
    Task& task = *link.waiter;
    (void)task.look_at_wait([&](const WaitReason&) { // its frames stay while it waits
        callers = callers_of(*task.private_.frame, std::span(calls).subspan(1));
    });
    calls.resize(1 + callers);
    return calls;
}

/// @brief Whether two looks have found the same waits.
bool is_same(const std::vector<WaitLink>& a, const std::vector<WaitLink>& b)
{
    return std::ranges::equal(a, b, [](const WaitLink& x, const WaitLink& y) {
        return x.waiter.get() == y.waiter.get() && x.reason.thing == y.reason.thing;
    });
}

bool leads_back(const std::vector<WaitLink>& links, const Task& task)
{
    return !links.empty() && links.back().holder.get() == &task;
}

} // namespace

std::string describe(const WaitLink& link, bool with_callers)
{
    std::vector<CallPlace> calls = calls_of(link);
    if (!with_callers)
        calls.resize(count_until_program(calls));
    std::string text = std::string("  waiting for ") + name_of(link.reason.kind) + ":\n" +
                       describe_places(calls);
    if (const std::uintptr_t started_at = link.waiter->private_.started_at)
        text += "  in a coroutine started here:\n" + describe_place({.code = started_at});
    return text;
}

std::vector<WaitLink> follow_waits(Task& first)
{
    const Hidden from_race_detector; // looking at other tasks puts nobody in an order
    std::vector<WaitLink> links;
    TaskReference next(first);
    while (next) {
        WaitLink link;
        const bool waits = next->look_at_wait([&](const WaitReason& reason) {
            link.reason = reason;
            link.function_name = next->private_.frame->function_name;
            link.holder = holder_of(reason);
        });
        if (!waits)
            break;
        link.waiter = std::move(next);
        next = link.holder;
        links.push_back(std::move(link));
        if (std::ranges::any_of(links, [&](const WaitLink& seen) {
                return seen.waiter.get() == next.get();
            }))
            break;
    }
    return links;
}

void stop_if_in_circle(Task& task)
{
    const std::vector<WaitLink> links = follow_waits(task);
    if (!leads_back(links, task))
        return;
    // The links were not seen at the same time: one may have been gone before the next
    // one was there. But whoever waits for this task is stuck, because it does not run.
    // So the last link stays, and seen after that the one before it stays too, and so on.
    for (std::size_t look = 1; look < links.size(); ++look)
        if (!is_same(links, follow_waits(task)))
            return;
    std::string text = "coroutines wait for each other";
    for (const WaitLink& link : links)
        text += describe_below(link);
    slang_rt_panic("RT0026", text.c_str());
}

void stop_because_all_wait(const std::vector<TaskReference>& first_tasks)
{
    constexpr std::size_t kMostShown = 20;
    std::vector<const Task*> shown;
    std::string text = kAllWait;
    for (const TaskReference& first : first_tasks) {
        for (const WaitLink& link : follow_waits(*first)) {
            if (std::ranges::contains(shown, link.waiter.get()))
                break; // and so were those after it
            if (shown.size() == kMostShown) {
                slang_rt_panic("RT0026", (text + "\n  and more").c_str());
                return;
            }
            shown.push_back(link.waiter.get());
            text += describe_below(link);
        }
    }
    slang_rt_panic("RT0026", text.c_str());
}

void stop_if_only_thread_waits(WaitKind kind)
{
    if (Scheduler::current() != nullptr || count_process_threads() != 1)
        return;
    const std::string text = std::string(kAllWait) + "\n  waiting for " + name_of(kind);
    slang_rt_panic("RT0026", text.c_str());
}

void stop_because_left_behind(const std::vector<TaskReference>& tasks)
{
    std::string text = "the test has ended, but coroutines still wait";
    for (const TaskReference& task : tasks) {
        const std::vector<WaitLink> links = follow_waits(*task);
        if (!links.empty())
            text += describe_below(links.front());
    }
    slang_rt_panic("RT0027", text.c_str());
}

} // namespace slang::rt
