/// @file
/// @brief Tasks: results, joining, cancelling, detaching, and calls in between.

#include "coroutine_fixture.hpp"
#include "explore.hpp"
#include "wait_source_check.hpp"

#include "semaphore.hpp"

#include <catch2/catch_test_macros.hpp>

namespace slang::rt::test {
namespace {

/// Counts how many live; a frame that is destroyed twice or never shows here.
struct Counted {
    explicit Counted(int& living) : living_(living) { ++living_; }
    Counted(const Counted&) = delete;
    Counted& operator=(const Counted&) = delete;
    ~Counted() { --living_; }

private:
    int& living_;
};

TestCoroutine add_one(int& sum, int& living)
{
    const Counted here(living);
    co_await yield_turn();
    ++sum;
}

TestCoroutine add_through_a_call(int& sum, int& living)
{
    const Counted here(living);
    co_await add_one(sum, living);
}

/// Waits for a permit that may never come. `co_await` of a call ends the caller too
/// when compiled code does it; here the flag tells.
TestCoroutine wait_for_permit(Semaphore& semaphore, bool& was_cancelled, int& living)
{
    const Counted here(living);
    const bool has_it =
        co_await run_operation<AcquireOperation>(static_cast<Nothing*>(nullptr), &semaphore);
    was_cancelled = !has_it;
}

TestCoroutine wait_in_a_call(Semaphore& semaphore, bool& was_cancelled, int& living)
{
    const Counted here(living);
    co_await wait_for_permit(semaphore, was_cancelled, living);
}

TEST_CASE("Tasks that call, yield and end are all joined", "[coro][sim]")
{
    sim::explore("tasks: join", scheduler_search(), [] {
        int sums[2] = {};
        int living[2] = {};
        run_program(simulated_workers(2), [&]() -> TestCoroutine {
            return [](int* s, int* l) -> TestCoroutine {
                Task* const first = spawn(add_one(s[0], l[0]));
                Task* const second = spawn(add_through_a_call(s[1], l[1]));
                SIM_CHECK(co_await join(second));
                SIM_CHECK(co_await join(first));
            }(sums, living);
        });
        SIM_CHECK(sums[0] == 1 && sums[1] == 1);
        SIM_CHECK(living[0] == 0 && living[1] == 0);
    });
}

TEST_CASE("Dropping a handle cancels a wait inside a called function", "[coro][sim]")
{
    sim::explore("tasks: cancel in a call", scheduler_search(), [] {
        int living = 0;
        bool was_cancelled = false;
        run_program(simulated_workers(2), [&]() -> TestCoroutine {
            return [](bool& cancelled, int& alive) -> TestCoroutine {
                Semaphore never(0);
                Task* const task = spawn(wait_in_a_call(never, cancelled, alive));
                SIM_CHECK(co_await cancel_and_drop(task));
                SIM_CHECK(alive == 0); // its destructors have run already
            }(was_cancelled, living);
        });
        SIM_CHECK(was_cancelled);
    });
}

TEST_CASE("Dropping a handle meets the end of its task", "[coro][sim]")
{
    sim::explore("tasks: drop at the end", scheduler_search(), [] {
        int sum = 0;
        int living = 0;
        run_program(simulated_workers(2), [&]() -> TestCoroutine {
            return [](int& s, int& l) -> TestCoroutine {
                Task* const task = spawn(add_one(s, l));
                SIM_CHECK(co_await cancel_and_drop(task));
                SIM_CHECK(l == 0);
            }(sum, living);
        });
    });
}

TEST_CASE("Cancelling whoever joins leaves it the handle", "[coro][sim]")
{
    sim::explore("tasks: cancel a joiner", scheduler_search(), [] {
        int sum = 0;
        int living = 0;
        run_program(simulated_workers(2), [&]() -> TestCoroutine {
            return [](int& s, int& l) -> TestCoroutine {
                const auto joiner = [](int& s2, int& l2) -> TestCoroutine {
                    Task* const inner = spawn(add_one(s2, l2));
                    if (!co_await join(inner)) {
                        const bool dropped = co_await cancel_and_drop(inner);
                        SIM_CHECK(dropped);
                    }
                };
                Task* const task = spawn(joiner(s, l));
                SIM_CHECK(co_await cancel_and_drop(task));
                SIM_CHECK(l == 0);
            }(sum, living);
        });
    });
}

/// Detaches a task that waits forever, perhaps after `main` has returned.
TestCoroutine detach_another(Semaphore& never, bool& was_cancelled, int& living)
{
    const Counted here(living);
    spawn(wait_in_a_call(never, was_cancelled, living))->detach();
    co_return;
}

TEST_CASE("Detached tasks end before the program does", "[coro][sim]")
{
    sim::explore("tasks: detach", scheduler_search(), [] {
        const std::int64_t began = sync::now_ns();
        int living = 0;
        bool was_cancelled = false;
        Semaphore never(0);
        run_program(simulated_workers(2), [&]() -> TestCoroutine {
            return [](Semaphore& s, bool& cancelled, int& alive) -> TestCoroutine {
                spawn(wait_in_a_call(s, cancelled, alive))->detach();
                co_return;
            }(never, was_cancelled, living);
        });
        SIM_CHECK(living == 0);
        SIM_CHECK(sync::now_ns() == began); // nobody had to wait for a deadline
    });
    sim::explore("tasks: detach late", scheduler_search(), [] {
        const std::int64_t began = sync::now_ns();
        int living = 0;
        bool was_cancelled = false;
        Semaphore never(0);
        run_program(simulated_workers(2), [&]() -> TestCoroutine {
            return [](Semaphore& s, bool& cancelled, int& alive) -> TestCoroutine {
                spawn(detach_another(s, cancelled, alive))->detach();
                co_return;
            }(never, was_cancelled, living);
        });
        SIM_CHECK(living == 0);
        SIM_CHECK(sync::now_ns() == began);
    });
    // `main` ends on another thread just when its own is woken to look for work. That one
    // leaves without looking, and must not keep the others from being woken.
    sim::explore("tasks: detach before the end", scheduler_search(), [] {
        const std::int64_t began = sync::now_ns();
        int living = 0;
        bool was_cancelled = false;
        Semaphore never(0);
        run_program(simulated_workers(2), [&]() -> TestCoroutine {
            return [](Semaphore& s, bool& cancelled, int& alive) -> TestCoroutine {
                const auto release = [](Semaphore& go) -> TestCoroutine {
                    go.release();
                    co_return;
                };
                Semaphore go_on(0);
                Task* const other = spawn(release(go_on));
                SIM_CHECK(co_await run_operation<AcquireOperation>(
                    static_cast<Nothing*>(nullptr), &go_on));
                SIM_CHECK(co_await join(other));
                spawn(wait_in_a_call(s, cancelled, alive))->detach();
            }(never, was_cancelled, living);
        });
        SIM_CHECK(living == 0);
        SIM_CHECK(sync::now_ns() == began);
    });
}

} // namespace
} // namespace slang::rt::test
