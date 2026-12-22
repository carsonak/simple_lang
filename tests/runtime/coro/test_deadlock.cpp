/// @file
/// @brief Coroutines that wait forever are reported in every ordering, and others never.
///
/// The scenarios end the deadlock when it is reported, so that every run ends.

#include "coroutine_fixture.hpp"
#include "explore.hpp"
#include "mutex.hpp"
#include "scheduler_alone.hpp"
#include "semaphore.hpp"
#include "sleep.hpp"
#include "wait_source_check.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

using namespace slang::rt;
using namespace slang::rt::test;

namespace {

/// @brief Counts traps while it lives, and does something about each.
class ExpectTrap {
public:
    template <class EndIt>
    ExpectTrap(std::string_view code, EndIt end_it)
    {
        g_on_trap = [this, code, end_it](std::string_view given) {
            SIM_CHECK(given == code);
            ++count_;
            end_it();
        };
    }
    ~ExpectTrap() { g_on_trap = nullptr; }
    ExpectTrap(const ExpectTrap&) = delete;
    ExpectTrap& operator=(const ExpectTrap&) = delete;
    [[nodiscard]] int count() const { return count_; }

private:
    int count_ = 0;
};

auto acquire(Semaphore& semaphore)
{
    return run_operation<AcquireOperation>(static_cast<Nothing*>(nullptr), &semaphore);
}
auto lock(Mutex& mutex)
{
    return run_operation<LockOperation>(static_cast<Nothing*>(nullptr), &mutex);
}

TestCoroutine take(Semaphore& semaphore) { (void)co_await acquire(semaphore); }

TestCoroutine waits_for_nobody()
{
    Semaphore never(0);
    const ExpectTrap trap("RT0026", [&] { never.release(); });
    Task* const child = spawn(take(never));
    SIM_CHECK(co_await join(child));
    SIM_CHECK(trap.count() == 1);
}

/// Somebody sleeps, so nothing is reported, and then nobody does.
TestCoroutine release_later(Semaphore& semaphore)
{
    (void)co_await run_operation<SleepOperation>(static_cast<Nothing*>(nullptr),
                                                 std::int64_t{1000});
    semaphore.release();
}
TestCoroutine waits_for_a_sleeper()
{
    Semaphore semaphore(0);
    Task* const sleeper = spawn(release_later(semaphore));
    SIM_CHECK(co_await acquire(semaphore));
    SIM_CHECK(co_await join(sleeper));
}
TestCoroutine waits_for_nobody_after_a_sleep()
{
    Semaphore semaphore(0);
    const ExpectTrap trap("RT0026", [&] { semaphore.release(); });
    Task* const sleeper = spawn(release_later(semaphore));
    SIM_CHECK(co_await acquire(semaphore));
    SIM_CHECK(co_await acquire(semaphore));
    SIM_CHECK(trap.count() == 1);
    SIM_CHECK(co_await join(sleeper));
}

/// A descriptor is open, for which nobody waits. The monitor looks at it, perhaps just when
/// the last worker goes to sleep; then the monitor has to notice that all wait.
TestCoroutine waits_beside_an_open_descriptor()
{
    int error = 0;
    OutsideEvents& events = Scheduler::current()->events();
    Descriptor* const descriptor = events.open(0, error);
    {
        Semaphore never(0);
        const ExpectTrap trap("RT0026", [&] { never.release(); });
        Task* const child = spawn(take(never)); // the first task starts the monitor
        SIM_CHECK(co_await join(child));
        SIM_CHECK(trap.count() == 1);
    }
    events.close(*descriptor);
}

/// Holds one, wants the other. Meets its opposite only in some orderings.
TestCoroutine lock_both(Mutex& first, Mutex& second, int& cancelled)
{
    SIM_CHECK(co_await lock(first));
    if (co_await lock(second))
        second.release();
    else
        ++cancelled;
    first.release();
}
/// The first two only meet after both have one lock each.
TestCoroutine lock_both_slowly(Mutex& first, Mutex& second, sync::Atomic<int>& have_one,
                               int& cancelled)
{
    SIM_CHECK(co_await lock(first));
    have_one.fetch_add(1);
    while (have_one.load() < 2)
        co_await yield_turn();
    if (co_await lock(second))
        second.release();
    else
        ++cancelled;
    first.release();
}
TestCoroutine opposite_locks(bool always_meet)
{
    Mutex a;
    Mutex b;
    sync::Atomic<int> have_one{0};
    int cancelled = 0;
    int cancelled_too = 0;
    Task* one = nullptr;
    const ExpectTrap trap("RT0026", [&] { one->request_cancel(); });
    if (always_meet)
        one = &task_of(lock_both_slowly(a, b, have_one, cancelled));
    else
        one = &task_of(lock_both(a, b, cancelled));
    submit(*one, Placement::Next);
    Task* const two = spawn(always_meet ? lock_both_slowly(b, a, have_one, cancelled_too)
                                        : lock_both(b, a, cancelled_too));
    SIM_CHECK(co_await join(two));
    SIM_CHECK(co_await join(one));
    // Both see it when they close the circle at the same time.
    SIM_CHECK(trap.count() <= 2);
    SIM_CHECK(cancelled == (trap.count() > 0 ? 1 : 0));
    SIM_CHECK(cancelled_too == 0);
    if (always_meet)
        SIM_CHECK(trap.count() > 0);
}

/// Waits for a task that wants the lock which the waiting one has.
TestCoroutine lock_once(Mutex& mutex, bool& has_it)
{
    has_it = co_await lock(mutex);
    if (has_it)
        mutex.release();
}
TestCoroutine join_while_locked()
{
    Mutex mutex;
    bool has_it = true;
    SIM_CHECK(co_await lock(mutex));
    Task* const child = spawn(lock_once(mutex, has_it));
    {
        const ExpectTrap trap("RT0026", [&] { child->request_cancel(); });
        SIM_CHECK(co_await join(child));
        SIM_CHECK(trap.count() == 1 || trap.count() == 2); // as above
    }
    SIM_CHECK(!has_it);
    mutex.release();
}

TestCoroutine detach_and_end(Semaphore& semaphore, bool later)
{
    Task* const left = spawn(take(semaphore));
    left->detach();
    if (later)
        spawn(release_later(semaphore))->detach();
    co_return;
}

} // namespace

TEST_CASE("A program in which everybody waits is reported", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U}) {
        const std::string name = std::to_string(workers) + " workers";
        sim::explore("deadlock: nobody left, " + name, scheduler_search(),
                     [&] { run_program(simulated_workers(workers), waits_for_nobody); });
        sim::explore("deadlock: a sleeper is left, " + name, scheduler_search(),
                     [&] { run_program(simulated_workers(workers), waits_for_a_sleeper); });
        sim::explore("deadlock: after a sleep, " + name, scheduler_search(), [&] {
            run_program(simulated_workers(workers), waits_for_nobody_after_a_sleep);
        });
        SchedulerSettings with_monitor = simulated_workers(workers);
        with_monitor.has_monitor = true;
        sim::explore("deadlock: idle descriptor, " + name, scheduler_search(),
                     [&] { run_program(with_monitor, waits_beside_an_open_descriptor); });
    }
}

TEST_CASE("Coroutines that wait in a circle are reported", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U}) {
        const std::string name = std::to_string(workers) + " workers";
        sim::explore("circle: two locks, " + name, scheduler_search(), [&] {
            run_program(simulated_workers(workers), [] { return opposite_locks(true); });
        });
        sim::explore("circle: two locks by chance, " + name, scheduler_search(), [&] {
            run_program(simulated_workers(workers), [] { return opposite_locks(false); });
        });
        sim::explore("circle: lock and task, " + name, scheduler_search(),
                     [&] { run_program(simulated_workers(workers), join_while_locked); });
    }
}

TEST_CASE("A test that leaves coroutines waiting is reported", "[coro][sim]")
{
    for (const bool later : {false, true}) {
        sim::explore(later ? "left behind: woken by time" : "left behind: forever",
                     scheduler_search(), [&] {
                         Semaphore semaphore(0);
                         const ExpectTrap trap("RT0027", [] {});
                         {
                             Scheduler scheduler(simulated_workers(2));
                             Task& main_task = task_of(detach_and_end(semaphore, later));
                             scheduler.run_main(main_task);
                             main_task.drop_reference();
                             SIM_CHECK(scheduler.stop_if_tasks_are_left(sync::now_ns() +
                                                                        1'000'000'000));
                             SIM_CHECK(end_detached_tasks(scheduler, ExitWait{}, sync::now_ns()));
                         }
                         // One that sleeps may still wake the other.
                         SIM_CHECK(trap.count() == (later ? 0 : 1));
                     });
    }
}
