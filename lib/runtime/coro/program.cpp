/// @file
/// @brief Making and ending the program's scheduler, and running `main`.

#include "program.hpp"

#include "coroutine_memory.hpp"
#include "program_settings.hpp"

#include "slang/runtime/rt_test.h"

#include <memory>

namespace slang::rt {

using sync::LockScope;

namespace {
sync::Lock g_making_scheduler;
} // namespace

Scheduler& program_scheduler()
{
    if (Scheduler* const running = Scheduler::current())
        return *running;
    const LockScope scope(g_making_scheduler); // two threads may start the first task
    if (Scheduler* const running = Scheduler::current())
        return *running;
    // The constructor makes it the current one; end_program() deletes it.
    return *new Scheduler(read_program_settings());
}

void run_main_task(FrameHeader& first_frame)
{
    Scheduler& scheduler = program_scheduler();
    Task& main_task = new_task(0, nullptr);
    first_frame.task = &main_task;
    main_task.private_.frame = &first_frame;
    scheduler.run_main(main_task);
    main_task.drop_reference();
}

bool end_program()
{
    Scheduler* const scheduler = Scheduler::current();
    if (scheduler == nullptr)
        return true;
    if (slang_rt_test_is_running() != 0)
        scheduler->stop_if_tasks_are_left(kLongestGoodbyeNs);
    if (!scheduler->end_detached_tasks(kLongestGoodbyeNs))
        return false;
    delete scheduler;
    return true;
}

} // namespace slang::rt
