/// @file
/// @brief Connects turns with stack checks, traces and profiles.

#include "turn_hooks.hpp"

#include "call_places.hpp"

#include "../rt_trace.hpp"

#include "slang/runtime/rt_profile.h"
#include "slang/runtime/rt_stack.h"

#include <array>
#include <cstdio>

namespace slang::rt {

namespace {
/// @brief What a trace says after the function that runs.
std::string describe_running_task(const void* coroutine)
{
    const auto& task = static_cast<const Task*>(coroutine)->private_;
    std::array<CallPlace, kMostCalls> callers;
    std::string text =
        describe_places(std::span(callers).first(callers_of(*task.frame, callers)));
    if (task.started_at != 0)
        text += "  in a coroutine started here:\n" + describe_place({.code = task.started_at});
    return text;
}
} // namespace

void on_worker_thread_began() { slang_rt_stack_watch(); }

void on_turn_begins(Task& task) noexcept
{
    set_running_coroutine(&task, describe_running_task);
    swap_trace_stack(task.private_.call_trace);
}

void on_turn_ends(Task& task) noexcept
{
    swap_trace_stack(task.private_.call_trace);
    set_running_coroutine(nullptr, nullptr);
}

void on_task_started() noexcept { slang_rt_profile_record_coro_spawn(); }

void on_task_yields() noexcept { slang_rt_profile_record_coro_yield(); }

std::string describe_place(const CallPlace& place) { return format_place(place); }

std::size_t capture_calls_of_this_thread(std::span<CallPlace> room) noexcept
{
    return capture_calls(room);
}

std::string describe_stack(std::span<const CallPlace> calls) { return format_calls(calls); }

void print_message(const std::string& text)
{
    // What was printed before is not flushed first: a task that hangs may be printing.
    (void)std::fputs(text.c_str(), stderr);
}

void on_task_destroyed(Task& task) noexcept
{
    destroy_trace_stack(task.private_.call_trace);
}

} // namespace slang::rt
