/// @file
/// @brief Making and ending the program's scheduler, and running `main`.

#include "program.hpp"

#include "coroutine_memory.hpp"
#include "program_settings.hpp"
#include "system_process.hpp"
#include "task_fiber.hpp"
#include "turn_hooks.hpp"

#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_process.h"
#include "slang/runtime/rt_string.h"
#include "slang/runtime/rt_test.h"

#include <algorithm>
#include <cstdint>
#include <string>

namespace slang::rt {

using sync::LockScope;

namespace {
sync::Lock g_making_scheduler;
sync::Lock g_exit_wait_lock;
ExitWait g_exit_wait SLANG_GUARDED_BY(g_exit_wait_lock);
/// Whether the program goes on to its end although some tasks have not stopped.
sync::Atomic<bool> g_tasks_are_left{false};

/// @brief The part of end_program() that waits.
/// @param scheduler The program's.
/// @return False when some tasks still run.
bool end_tasks(Scheduler& scheduler) {
  const std::int64_t main_ended = sync::now_ns();
  slang_rt_stdout_flush_if_free(); // from here on a signal ends the program at once
  if (TaskFiber::was_one_missing())
    print_message("slang: --race tells " + std::to_string(kMostFibers) +
                  " coroutines apart at a time, and there were more: it may have missed races "
                  "between the others\n");
  restore_stop_signals();
  ExitWait wait;
  {
    const LockScope scope(g_exit_wait_lock);
    wait = g_exit_wait;
  }
  wait = read_exit_wait(wait);
  const bool is_test = slang_rt_test_is_running() != 0;
  if (is_test && !scheduler.stop_if_tasks_are_left(
                     main_ended + std::min(wait.report_after_ns, wait.longest_ns) / 2))
    print_message("slang: some coroutines still run after the test, so it is not known "
                  "whether others wait forever\n");
  if (end_detached_tasks(scheduler, wait, main_ended))
    return true;
  if (is_test)
    slang_rt_panic("RT0027", "the test has ended, but coroutines still run");
  g_tasks_are_left.store(true);
  return false;
}
} // namespace

Scheduler& program_scheduler() {
  if (Scheduler* const running = Scheduler::current())
    return *running;
  const LockScope scope(g_making_scheduler); // two threads may start the first task
  if (Scheduler* const running = Scheduler::current())
    return *running;
  // The constructor makes it the current one; end_program() deletes it.
  return *new Scheduler(read_program_settings());
}

std::int64_t run_main_task(FrameHeader& first_frame, std::int64_t (*status_of)(void* result),
                           void* result) {
  Scheduler& scheduler = program_scheduler();
  Task& main_task = new_task(0, 1, nullptr);
  main_task.set_first_function(first_frame, scheduler.settings().limits.stack_bytes);
  std::int64_t status = 0;
  scheduler.run_main(main_task, [&](bool is_first_thread) {
    status = status_of(result);
    if (!is_first_thread && !end_tasks(scheduler))
      slang_rt_process_exit(static_cast<std::int32_t>(status));
  });
  main_task.drop_reference();
  return status;
}

void set_exit_wait(const ExitWait& wait) {
  const LockScope scope(g_exit_wait_lock);
  g_exit_wait = wait;
}

bool end_program() {
  if (g_tasks_are_left.load())
    return false;
  Scheduler* const scheduler = Scheduler::current();
  if (scheduler == nullptr) {
    restore_stop_signals();
    return true;
  }
  if (!end_tasks(*scheduler))
    return false;
  delete scheduler;
  return true;
}

} // namespace slang::rt
