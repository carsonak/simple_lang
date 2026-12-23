/// @file
/// @brief The end of a program waits for destructors as long as it says, and tells about
///        those that take longer. Time is simulated, so no second really passes.

#include "coroutine_fixture.hpp"
#include "exit_wait.hpp"
#include "explore.hpp"
#include "mutex.hpp"
#include "scheduler_alone.hpp"
#include "semaphore.hpp"
#include "sleep.hpp"
#include "wait_source_check.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using namespace slang::rt;
using namespace slang::rt::test;

namespace {

constexpr std::int64_t kSecond = 1'000'000'000;

/// @brief Collects what is reported while it lives.
class Reports {
public:
    Reports()
    {
        g_on_message = [this](const std::string& text) { texts_.push_back(text); };
    }
    ~Reports() { g_on_message = nullptr; }
    Reports(const Reports&) = delete;
    Reports& operator=(const Reports&) = delete;
    [[nodiscard]] const std::vector<std::string>& texts() const { return texts_; }

private:
    std::vector<std::string> texts_;
};

/// Has a destructor that takes @p length and cannot be cancelled.
TestCoroutine ends_slowly(Semaphore& has_begun, std::int64_t length, bool& has_ended)
{
    ++this_task().private_.cleanup_depth;
    has_begun.release();
    (void)co_await run_operation<SleepOperation>(static_cast<Nothing*>(nullptr), length);
    has_ended = true;
    --this_task().private_.cleanup_depth;
}

/// `main`: a task that never began would be cancelled without running at all.
TestCoroutine leaves_one_behind(Semaphore& has_begun, std::int64_t length, bool& has_ended)
{
    spawn(ends_slowly(has_begun, length, has_ended))->detach();
    SIM_CHECK(co_await run_operation<AcquireOperation>(static_cast<Nothing*>(nullptr),
                                                       &has_begun));
}

/// @brief What is expected of one end.
struct Expected {
    bool all_ended = true;
    std::int64_t after = 0;  ///< time from the end of `main` to the end of the wait
    std::size_t reports = 0; ///< messages on standard error
};

/// @brief Ends a program whose detached task needs @p length for its destructor.
void check_end(const std::string& name, const ExitWait& wait, std::int64_t length,
               const Expected& expected)
{
    sim::explore("exit: " + name, scheduler_search(), [&] {
        Semaphore has_begun(0);
        bool has_ended = false;
        const Reports reports;
        Scheduler scheduler(simulated_workers(2));
        Task& main_task = task_of(leaves_one_behind(has_begun, length, has_ended));
        scheduler.run_main(main_task);
        main_task.drop_reference();

        const std::int64_t main_ended = sync::now_ns();
        SIM_CHECK(end_detached_tasks(scheduler, wait, main_ended) == expected.all_ended);
        SIM_CHECK(has_ended == expected.all_ended);
        // The task began to sleep a little before `main` ended, or just after.
        const std::int64_t took = sync::now_ns() - main_ended;
        SIM_CHECK(took <= expected.after && took > expected.after - kSecond / 10);
        SIM_CHECK(reports.texts().size() == expected.reports);
        for (const std::string& text : reports.texts())
            SIM_CHECK(text.contains("1 coroutine"));
        // A real program would end now. This one has to stop its threads.
        SIM_CHECK(scheduler.detached_tasks().wait_until_none(ExitWait::kNoLimit));
        SIM_CHECK(has_ended);
    });
}

} // namespace

TEST_CASE("The end of a program waits for destructors, up to a limit", "[coro][sim]")
{
    const ExitWait usual;
    check_end("nobody notices a short one", usual, 2 * kSecond, {.after = 2 * kSecond});
    check_end("a long one is reported", usual, 4 * kSecond,
              {.after = 4 * kSecond, .reports = 1});
    check_end("too long", usual, 6 * kSecond,
              {.all_ended = false, .after = 5 * kSecond, .reports = 2});

    ExitWait changed;
    changed.longest_ns = ExitWait::kNoLimit;
    check_end("no limit", changed, 60 * kSecond, {.after = 60 * kSecond, .reports = 1});
    changed.longest_ns = 0;
    check_end("no wait", changed, kSecond, {.all_ended = false, .after = 0, .reports = 1});
    changed.longest_ns = 2 * kSecond; // before the report would come
    check_end("reported at the limit", changed, 3 * kSecond,
              {.all_ended = false, .after = 2 * kSecond, .reports = 1});
    changed.longest_ns = 8 * kSecond;
    changed.report_after_ns = 0;
    check_end("reported at once", changed, kSecond, {.after = kSecond, .reports = 1});
}

namespace {

/// Blocks its thread, as a C function or an endless destructor does.
TestCoroutine blocks_thread(Semaphore& has_begun, sync::Signal& let_go)
{
    has_begun.release();
    let_go.sleep();
    co_return;
}
TestCoroutine leaves_blocker_behind(Semaphore& has_begun, sync::Signal& let_go)
{
    spawn(blocks_thread(has_begun, let_go))->detach();
    SIM_CHECK(co_await run_operation<AcquireOperation>(static_cast<Nothing*>(nullptr),
                                                       &has_begun));
}

} // namespace

TEST_CASE("The end of main is seen although the first thread is stuck", "[coro][sim]")
{
    sim::explore("exit: first thread stuck", scheduler_search(), [] {
        Semaphore has_begun(0);
        sync::Signal let_go;
        const Reports reports;
        Scheduler scheduler(simulated_workers(2));
        Task& main_task = task_of(leaves_blocker_behind(has_begun, let_go));
        int calls = 0;
        const std::int64_t begun = sync::now_ns();
        // Only this lets the blocker go on, so without it run_main() would never return.
        const auto give_up = [&] {
            SIM_CHECK(sync::now_ns() - begun < kSecond);
            ExitWait wait;
            wait.longest_ns = 2 * kSecond;
            SIM_CHECK(!end_detached_tasks(scheduler, wait, sync::now_ns()));
            SIM_CHECK(reports.texts().size() == 1);
            let_go.wake();
        };
        scheduler.run_main(main_task, [&](bool is_first_thread) {
            ++calls;
            if (!is_first_thread)
                give_up();
        });
        main_task.drop_reference();
        SIM_CHECK(calls == 1);
        if (reports.texts().empty())
            give_up(); // `main` has ended here, and another thread is stuck
        SIM_CHECK(scheduler.detached_tasks().wait_until_none(ExitWait::kNoLimit));
    });
}

namespace {

TestCoroutine acquire_inside(Mutex& mutex)
{
    (void)co_await run_operation<LockOperation>(static_cast<Nothing*>(nullptr), &mutex);
}
/// Waits for a lock in a function that it calls, and cannot be cancelled.
TestCoroutine wants_lock(Mutex& mutex, Semaphore& has_begun)
{
    ++this_task().private_.cleanup_depth;
    has_begun.release();
    co_await acquire_inside(mutex);
    mutex.release();
    --this_task().private_.cleanup_depth;
}
TestCoroutine keeps_lock(Mutex& mutex, Semaphore& has_begun, sync::Atomic<bool>& let_go)
{
    ++this_task().private_.cleanup_depth;
    co_await acquire_inside(mutex);
    has_begun.release();
    while (!let_go.load())
        co_await yield_turn();
    mutex.release();
    --this_task().private_.cleanup_depth;
}
TestCoroutine leaves_two_behind(Mutex& mutex, Semaphore& has_begun,
                                sync::Atomic<bool>& let_go)
{
    const auto begun = [&] {
        return run_operation<AcquireOperation>(static_cast<Nothing*>(nullptr), &has_begun);
    };
    spawn(keeps_lock(mutex, has_begun, let_go))->detach();
    SIM_CHECK(co_await begun());
    spawn(wants_lock(mutex, has_begun))->detach();
    SIM_CHECK(co_await begun());
}

std::size_t count(const std::string& text, const std::string& part)
{
    std::size_t found = 0;
    for (std::size_t at = text.find(part); at != std::string::npos;
         at = text.find(part, at + 1))
        ++found;
    return found;
}

} // namespace

TEST_CASE("The report of the end says as much as was asked for", "[coro][sim]")
{
    sim::explore("exit: details", scheduler_search(), [] {
        Mutex mutex;
        Semaphore has_begun(0);
        sync::Atomic<bool> let_go{false};
        Scheduler scheduler(simulated_workers(2));
        Task& main_task = task_of(leaves_two_behind(mutex, has_begun, let_go));
        scheduler.run_main(main_task);
        main_task.drop_reference();

        DetachedTasks& tasks = scheduler.detached_tasks();
        const std::vector<TaskReference> left = tasks.list();
        SIM_CHECK(left.size() == 2);
        SIM_CHECK(describe_tasks(scheduler, left, ExitDetail::Count).empty());
        const std::string list = describe_tasks(scheduler, left, ExitDetail::List);
        const std::string calls = describe_tasks(scheduler, left, ExitDetail::Calls);
        // The one that has the lock runs. The other one may not have come to its wait yet.
        SIM_CHECK(count(list, "still running") == 2);
        SIM_CHECK(count(list, "waiting for a Mutex") <= 1);
        SIM_CHECK(count(list, "in some calls") == 0);
        SIM_CHECK(count(calls, "in some calls") <= 2);
        let_go.store(true);
        SIM_CHECK(tasks.wait_until_none(ExitWait::kNoLimit));
    });
}
