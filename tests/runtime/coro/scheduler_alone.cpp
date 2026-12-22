/// @file
/// @brief What the scheduler needs from the rest of the runtime, for tests of it alone:
///        nobody is told about turns, and a trap ends the scenario.

#include "explore.hpp"
#include "turn_hooks.hpp"

#include "slang/runtime/rt_panic.h"

/// @cond
extern "C" void slang_rt_panic(const char* /*code*/, const char* message)
{
    slang::rt::sim::check_failed(message, __FILE__, __LINE__);
}
/// @endcond

namespace slang::rt {

void on_worker_thread_began() {}
void on_turn_begins(Task& /*task*/) noexcept {}
void on_turn_ends(Task& /*task*/) noexcept {}
void on_task_started() noexcept {}
void on_task_yields() noexcept {}
void on_task_destroyed(Task& /*task*/) noexcept {}

} // namespace slang::rt
