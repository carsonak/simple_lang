/// @file
/// @brief Sleeping, and who watches the time. The simulator's clock moves on only when
///        every thread waits, so these tests are exact and take no time.

#include "wait_source_check.hpp"

#include "semaphore.hpp"
#include "sleep.hpp"
#include "task_join.hpp"
#include "timer_heap.hpp"
#include "wait_group.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace slang::rt::test {
namespace {

constexpr std::int64_t kMilli = 1'000'000;

/// @brief `co_await sleep_for(ns)`; gives false when cancelled.
/// @param duration_ns How long.
/// @return The operation.
auto sleep_for(std::int64_t duration_ns)
{
    return run_operation<SleepOperation>(static_cast<Nothing*>(nullptr), duration_ns);
}

/// @brief Sleeps, and then takes the next number.
/// @param duration_ns How long.
/// @param next Next number.
/// @param mine The number taken; -1 when cancelled.
TestCoroutine sleep_and_count(std::int64_t duration_ns, sync::Atomic<int>& next, int& mine)
{
    mine = co_await sleep_for(duration_ns) ? next.fetch_add(1) : -1;
}

TestCoroutine sleeps_as_long_as_asked()
{
    const std::int64_t start = sync::now_ns();
    SIM_CHECK(co_await sleep_for(5 * kMilli));
    SIM_CHECK(sync::now_ns() == start + 5 * kMilli);
    SIM_CHECK(co_await sleep_for(0));
    SIM_CHECK(co_await sleep_for(-1));
    SIM_CHECK(sync::now_ns() == start + 5 * kMilli);
}

/// The later deadline comes first, so whoever watches has to be told of the earlier one.
TestCoroutine earlier_deadline_comes_later()
{
    sync::Atomic<int> next{0};
    std::array<int, 3> order{};
    Task* const longest = spawn(sleep_and_count(30 * kMilli, next, order[2]));
    Task* const middle = spawn(sleep_and_count(20 * kMilli, next, order[1]));
    co_await yield_turn();
    const std::int64_t start = sync::now_ns();
    Task* const shortest = spawn(sleep_and_count(10 * kMilli, next, order[0]));
    SIM_CHECK(co_await join(shortest));
    SIM_CHECK(sync::now_ns() == start + 10 * kMilli);
    SIM_CHECK(co_await join(middle));
    SIM_CHECK(co_await join(longest));
    for (int i = 0; i < 3; ++i)
        SIM_CHECK(order[static_cast<std::size_t>(i)] == i);
}

TEST_CASE("Sleeping takes as long as asked", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U})
        sim::explore("sleep: " + std::to_string(workers) + " workers", scheduler_search(),
                     [&] { run_program(simulated_workers(workers), sleeps_as_long_as_asked); });
}

TEST_CASE("Sleepers wake in the order of their deadlines", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U})
        sim::explore("sleep: order, " + std::to_string(workers) + " workers",
                     scheduler_search(), [&] {
                         run_program(simulated_workers(workers),
                                     earlier_deadline_comes_later);
                     });
}

/// The cancel comes before, while and after the sleep begins, or as it ends.
TestCoroutine cancelled_sleep()
{
    sync::Atomic<int> next{0};
    int mine = 7;
    Task* const sleeper = spawn(sleep_and_count(1, next, mine));
    (void)co_await cancel_and_drop(sleeper);
    SIM_CHECK(mine == -1 || mine == 0);
    // Whatever is left in a heap would end this one too early or not at all.
    const std::int64_t start = sync::now_ns();
    SIM_CHECK(co_await sleep_for(kMilli));
    SIM_CHECK(sync::now_ns() == start + kMilli);
}

TEST_CASE("Cancelling a sleep takes its deadline back", "[coro][sim]")
{
    sim::explore("sleep: cancelled", scheduler_search(),
                 [] { run_program(simulated_workers(2), cancelled_sleep); });
}

/// @brief Blocks its thread, and says so, until the sleeper has woken it.
/// @param signal What it sleeps on.
TestCoroutine block_until(sync::Signal& signal)
{
    const BlockingScope scope;
    signal.sleep();
    co_return;
}
TestCoroutine sleep_and_wake(sync::Signal& signal)
{
    SIM_CHECK(co_await sleep_for(kMilli));
    signal.wake();
}

TestCoroutine timer_beside_blocked_worker()
{
    sync::Signal signal;
    Task* const sleeper = spawn(sleep_and_wake(signal));
    co_await yield_turn();
    Task* const blocked = spawn(block_until(signal));
    SIM_CHECK(co_await join(blocked));
    SIM_CHECK(co_await join(sleeper));
}

TEST_CASE("A timer fires while a worker is blocked", "[coro][sim]")
{
    // With one worker, the one that blocks is the only one that could watch.
    for (const std::uint32_t workers : {1U, 2U})
        sim::explore("sleep: beside " + std::to_string(workers) + " blocked",
                     scheduler_search(), [&] {
                         run_program(simulated_workers(workers),
                                     timer_beside_blocked_worker);
                     });
}

/// The watcher is called away for work, and the time still has to be watched.
TestCoroutine work_while_somebody_sleeps()
{
    Semaphore semaphore(0);
    sync::Atomic<int> next{0};
    int mine = 0;
    const std::int64_t start = sync::now_ns();
    Task* const sleeper = spawn(sleep_and_count(kMilli, next, mine));
    sync::Thread outside;
    (void)outside.start([](void* s) { static_cast<Semaphore*>(s)->release(); }, &semaphore,
                        0);
    SIM_CHECK(co_await run_operation<AcquireOperation>(static_cast<Nothing*>(nullptr),
                                                       &semaphore));
    SIM_CHECK(sync::now_ns() == start); // it did not wait for the deadline
    outside.join();
    SIM_CHECK(co_await join(sleeper));
}

TEST_CASE("The watcher takes work and the time is still watched", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U})
        sim::explore("sleep: work for " + std::to_string(workers), scheduler_search(), [&] {
            run_program(simulated_workers(workers), work_while_somebody_sleeps);
        });
}

/// Computes without waiting, but lets others go first, until the sleeper has had its turn.
TestCoroutine computing_beside_a_sleeper()
{
    sync::Atomic<int> next{1};
    int mine = 0;
    Task* const sleeper = spawn(sleep_and_count(kMilli, next, mine));
    for (int turns = 0; next.load() == 1; ++turns) {
        SIM_CHECK(turns < 100); // no idle worker watches, so the busy one has to look
        sim::let_time_pass(kMilli / 4);
        co_await yield_turn();
    }
    SIM_CHECK(co_await join(sleeper));
}

TEST_CASE("A timer fires while every worker is busy", "[coro][sim]")
{
    sim::explore("sleep: beside a busy worker", {.max_exhaustive_runs = 200, .random_runs = 200},
                 [] { run_program(simulated_workers(1), computing_beside_a_sleeper); });
}

/// Ends on any worker, while the thread of `main` or another one watches the time.
TestCoroutine main_ends_beside_a_sleeper()
{
    const auto far_too_long = []() -> TestCoroutine {
        SIM_CHECK(!co_await sleep_for(1000 * kMilli)); // only cancelling ends it
    };
    const auto release = [](Semaphore& semaphore) -> TestCoroutine {
        semaphore.release();
        co_return;
    };
    Semaphore semaphore(0);
    spawn(far_too_long())->detach();
    co_await yield_turn();
    Task* const other = spawn(release(semaphore));
    SIM_CHECK(co_await run_operation<AcquireOperation>(static_cast<Nothing*>(nullptr),
                                                       &semaphore));
    SIM_CHECK(co_await join(other));
}

/// The task needs as long as the other one is ready to wait.
TestCoroutine ends_at_the_deadline()
{
    sync::Atomic<int> next{0};
    int mine = 7;
    Task* const sleeper = spawn(sleep_and_count(kMilli, next, mine));
    std::int32_t is_done = 0;
    SIM_CHECK(co_await run_operation<DoneWithinOperation>(&is_done, sleeper, kMilli));
    // It may end right after the wait has found that it has not.
    SIM_CHECK(is_done == 0 || sleeper->is_done());
    std::int32_t is_done_later = 0;
    SIM_CHECK(co_await run_operation<DoneWithinOperation>(&is_done_later, sleeper, 9 * kMilli));
    SIM_CHECK(is_done_later == 1);
    SIM_CHECK(co_await join(sleeper));
    SIM_CHECK(mine == 0);
}

/// Too early, and then cancelled while it waits with a time limit.
TestCoroutine waits_with_a_limit(Task* target, bool& was_cancelled)
{
    std::int32_t is_done = 0;
    was_cancelled = !co_await run_operation<DoneWithinOperation>(&is_done, target, kMilli);
}
TestCoroutine cancelled_timed_wait()
{
    sync::Atomic<int> next{0};
    int mine = 7;
    const std::int64_t start = sync::now_ns();
    Task* const sleeper = spawn(sleep_and_count(3 * kMilli, next, mine));
    std::int32_t is_done = 1;
    SIM_CHECK(co_await run_operation<DoneWithinOperation>(&is_done, sleeper, std::int64_t{0}));
    SIM_CHECK(is_done == 0);
    bool was_cancelled = false;
    Task* const waiter = spawn(waits_with_a_limit(sleeper, was_cancelled));
    (void)co_await cancel_and_drop(waiter);
    SIM_CHECK(was_cancelled);
    SIM_CHECK(sync::now_ns() == start);
    (void)co_await cancel_and_drop(sleeper);
    SIM_CHECK(sync::now_ns() == start);
}

TEST_CASE("Waiting for a task with a time limit", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U}) {
        const std::string name = std::to_string(workers) + " workers";
        sim::explore("limit: meets the end, " + name, scheduler_search(),
                     [&] { run_program(simulated_workers(workers), ends_at_the_deadline); });
        sim::explore("limit: cancelled, " + name, scheduler_search(),
                     [&] { run_program(simulated_workers(workers), cancelled_timed_wait); });
    }
    sim::explore("limit: on a plain thread", scheduler_search(), [] {
        run_program(simulated_workers(2), []() -> TestCoroutine {
            return []() -> TestCoroutine {
                sync::Atomic<int> next{0};
                int mine = 7;
                Task* const sleeper = spawn(sleep_and_count(kMilli, next, mine));
                const bool is_done = done_within_in_thread(*sleeper, kMilli);
                SIM_CHECK(!is_done || sleeper->is_done());
                SIM_CHECK(done_within_in_thread(*sleeper, 9 * kMilli));
                SIM_CHECK(co_await join(sleeper));
            }();
        });
    });
}

TEST_CASE("Detached sleepers end with the program", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U})
        sim::explore("sleep: detached, " + std::to_string(workers) + " workers",
                     scheduler_search(), [&] {
                         const std::int64_t start = sync::now_ns();
                         run_program(simulated_workers(workers), main_ends_beside_a_sleeper);
                         SIM_CHECK(sync::now_ns() == start); // nobody waited for the time
                     });
}

TEST_CASE("A heap gives deadlines in order, whatever is taken out", "[coro]")
{
    constexpr std::size_t kCount = 200;
    sync::Signal signal;
    std::vector<WaitNode> nodes(kCount);
    std::vector<std::unique_ptr<WaitRecord>> records;
    TimerHeap heap;
    std::uint64_t random = 1;
    for (WaitNode& node : nodes) {
        random = random * 6364136223846793005U + 1442695040888963407U;
        records.push_back(std::make_unique<WaitRecord>(signal));
        node.record = records.back().get();
        node.index = static_cast<std::uint32_t>(records.size() - 1);
        node.deadline_ns = static_cast<std::int64_t>(random >> 60U); // many are equal
        if (records.size() == 1)
            node.deadline_ns = -1; // the earliest one is taken out below
        heap.add(node);
    }
    std::int64_t earliest = kNever;
    for (std::size_t i = 0; i < kCount; ++i) {
        if (i % 3 == 0)
            heap.remove(nodes[i]);
        else
            earliest = std::min(earliest, nodes[i].deadline_ns);
    }
    heap.remove(nodes[0]); // twice does no harm
    CHECK(heap.earliest() == earliest);

    std::size_t claimed = 0;
    for (std::int64_t now = 0; now < 16; ++now) {
        CHECK((heap.earliest() >= now));
        WaitNode* due = nullptr;
        (void)heap.claim_due(now, &due);
        for (; due != nullptr; due = due->next) {
            ++claimed;
            CHECK(!due->is_linked);
            CHECK(nodes[due->index].deadline_ns == now);
        }
    }
    CHECK(claimed == kCount - (kCount + 2) / 3);
    CHECK(heap.earliest() == kNever);
}

} // namespace
} // namespace slang::rt::test
