/// @file
/// @brief Connects turns with stack checks, traces and profiles.

#include "turn_hooks.hpp"

#include "../rt_trace.hpp"

#include "slang/runtime/rt_profile.h"
#include "slang/runtime/rt_stack.h"

#include <cstdio>

namespace slang::rt {

void on_worker_thread_began() { slang_rt_stack_watch(); }

void on_turn_begins(Task& task) noexcept
{
    set_coroutine_start(task.private_.started_at);
    swap_trace_stack(task.private_.call_trace);
}

void on_turn_ends(Task& task) noexcept
{
    swap_trace_stack(task.private_.call_trace);
    set_coroutine_start(0);
}

void on_task_started() noexcept { slang_rt_profile_record_coro_spawn(); }

void on_task_yields() noexcept { slang_rt_profile_record_coro_yield(); }

std::string describe_place(std::uintptr_t code, const char* function)
{
    return format_place(code, function);
}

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
