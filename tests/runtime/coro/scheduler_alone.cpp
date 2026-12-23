/// @file
/// @brief What the scheduler needs from the rest of the runtime, for tests of it alone: nobody is
///        told about turns, and a trap ends the scenario.

#include "scheduler_alone.hpp"

#include "explore.hpp"
#include "process_threads.hpp"
#include "running_calls.hpp"
#include "turn_hooks.hpp"

#include "slang/runtime/rt_panic.h"

namespace slang::rt::test {
std::function<void(std::string_view)> g_on_trap;
std::function<void(const std::string&)> g_on_message;
std::size_t g_process_threads = 0;
} // namespace slang::rt::test

// Stand in for functions of the runtime, whose headers document them.
/// @cond
extern "C" void slang_rt_panic(const char* code, const char* message) {
  if (slang::rt::test::g_on_trap)
    slang::rt::test::g_on_trap(code);
  else
    slang::rt::sim::check_failed(message, __FILE__, __LINE__);
}

/// @endcond

namespace slang::rt {

std::int64_t number_of_this_thread() noexcept {
  return 1;
}

std::string calls_of_thread(std::int64_t thread) {
  return thread == 0 ? "" : "  in some calls\n";
}

void print_message(const std::string& text) {
  if (test::g_on_message)
    test::g_on_message(text);
}

std::size_t count_process_threads() {
  return test::g_process_threads;
}

void on_worker_thread_began() {}

void on_turn_begins(Task& /*task*/) noexcept {}

void on_turn_ends(Task& /*task*/) noexcept {}

void on_task_started() noexcept {}

void on_task_yields() noexcept {}

std::string describe_place(const CallPlace& /*place*/) {
  return "  somewhere\n";
}

std::size_t capture_calls_of_this_thread(std::span<CallPlace> /*room*/) noexcept {
  return 0;
}

std::string describe_stack(std::span<const CallPlace> /*calls*/) {
  return {};
}

void on_task_destroyed(Task& /*task*/) noexcept {}

} // namespace slang::rt
