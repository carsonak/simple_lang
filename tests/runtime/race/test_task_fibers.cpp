/// @file
/// @brief What `--race` finds between tasks, and what it must not report.
///
/// Built with ThreadSanitizer, together with the runtime for `--race`. Reports are counted, so a
/// test can expect one, and none decides about the exit status.

#include "coroutine_fixture.hpp"
#include "semaphore.hpp"
#include "system_io.hpp"
#include "system_process.hpp"
#include "task_fiber.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <unistd.h>
#include <vector>

using namespace slang::rt;
using namespace slang::rt::test;

namespace {
std::atomic<int> g_reports{0};
} // namespace

// ThreadSanitizer calls these; its documentation describes them.
/// @cond
extern "C" {
void __tsan_on_report(void* /*report*/) {
  g_reports.fetch_add(1, std::memory_order_relaxed);
}

int __tsan_on_finalize(int /*has_reports*/) {
  return 0; // the tests decide about the exit status, and not the reports, which they expect
}
}

/// @endcond

namespace {

SchedulerSettings workers(std::uint32_t count) {
  SchedulerSettings settings;
  settings.limits.cores = count;
  settings.has_monitor = true;
  return settings;
}

/// @brief Runs a program.
/// @param worker_count How many workers.
/// @param main_call Its `main`.
/// @return How many reports there were.
template <class MainCall> int reports_of(std::uint32_t worker_count, MainCall main_call) {
  const int before = g_reports.load();
  run_program(workers(worker_count), main_call);
  return g_reports.load() - before;
}

TestCoroutine acquire(Semaphore& semaphore) {
  std::int64_t waits_since = 0;
  bool has_it = false;
  do
    has_it = co_await run_operation<AcquireOperation>(&waits_since, &semaphore, waits_since);
  while (has_it && waits_since != 0);
}

/// @brief Acquires a permit; a task that has to wait for it is woken before it has stopped.
class AcquireAndLingerOperation : public AcquireOperation {
public:
  using AcquireOperation::AcquireOperation;

  /// @copydoc AcquireOperation::start
  // NOLINTNEXTLINE(bugprone-derived-method-shadowing-base-method): the one that is called here
  [[nodiscard]] bool start(Semaphore* semaphore) {
    const bool has_to_stop = AcquireOperation::start(semaphore, 0);
    while (has_to_stop && record().is_open())
      sync::give_way();
    // The claim is made, and the task is woken right after it.
    if (has_to_stop)
      ::usleep(1000);
    return has_to_stop;
  }
};

/// @brief Fills some kilobytes of the stack, so that tasks use the same places of it.
[[gnu::noinline]] int use_stack(int depth) {
  volatile int room[256];
  for (volatile int& place : room)
    place = depth;
  return depth == 0 ? room[7] : use_stack(depth - 1) + room[depth];
}

/// @tparam kCaller A race between the same two places is reported once in a run.
template <std::uint32_t kCaller> TestCoroutine add_one(int& number) {
  ++number;
  co_return;
}

TestCoroutine add_some(int& number, int turns) {
  for (int i = 0; i < turns; ++i) {
    ++number;
    (void)use_stack(4);
    co_await YieldTurn();
  }
}

/// @brief Starts a task for each number that adds to it.
/// @param numbers Must stay in place until the tasks have been joined.
/// @param turns How often each adds 1.
/// @return The tasks, to be joined.
std::vector<Task*> spawn_adding(std::vector<int>& numbers, int turns) {
  std::vector<Task*> tasks;
  tasks.reserve(numbers.size());
  for (int& number : numbers)
    tasks.push_back(spawn(add_some(number, turns)));
  return tasks;
}

} // namespace

TEMPLATE_TEST_CASE_SIG("Tasks that change the same variable are reported on any number of workers",
                       "[race]", ((std::uint32_t kWorkers), kWorkers), 1, 2, 4) {
  int number = 0;
  const int reports = reports_of(kWorkers, [&]() -> TestCoroutine {
    Task* const one = spawn(add_one<kWorkers>(number));
    Task* const other = spawn(add_one<kWorkers>(number));
    (void)co_await join(one);
    (void)co_await join(other);
  });
  CHECK(reports > 0);
}

TEST_CASE("A task and the one that started it are in no order afterwards", "[race]") {
  int number = 0;
  const int reports = reports_of(1, [&]() -> TestCoroutine {
    ++number; // before the start: fine
    Task* const child = spawn(add_one<0>(number));
    co_await YieldTurn();
    ++number;
    (void)co_await join(child);
  });
  CHECK(reports > 0);
}

TEST_CASE("Tasks that hand a variable on are not reported", "[race]") {
  for (const std::uint32_t count : {1U, 2U, 4U}) {
    INFO(count << " workers");
    int number = 0;
    const int reports = reports_of(count, [&]() -> TestCoroutine {
      Semaphore turn(1);
      const auto add_in_turn = [&]() -> TestCoroutine {
        for (int i = 0; i < 50; ++i) {
          (void)co_await acquire(turn);
          ++number;
          (void)use_stack(4);
          turn.release();
          co_await YieldTurn();
        }
      };
      std::array<Task*, 20> tasks{};
      for (Task*& task : tasks)
        task = spawn(add_in_turn());
      for (Task* const task : tasks)
        (void)co_await join(task);
      ++number;
    });
    CHECK(reports == 0);
    CHECK(number == 1001);
  }
}

TEST_CASE("Tasks with variables of their own are not reported when they share memory in turn",
          "[race]") {
  // One after the other they get the same frames, stacks and fibers, and many at a time.
  for (const std::uint32_t count : {1U, 4U}) {
    INFO(count << " workers");
    std::vector<int> numbers(400);
    const int reports = reports_of(count, [&]() -> TestCoroutine {
      for (int round = 0; round < 5; ++round) {
        for (Task* const task : spawn_adding(numbers, 3))
          (void)co_await join(task);
      }
    });
    CHECK(reports == 0);
    for (const int number : numbers)
      REQUIRE(number == 15);
  }
}

TEST_CASE("Whoever ends the program may read what main has written, on any thread", "[race]") {
  const int before = g_reports.load();
  int ended_elsewhere = 0;
  for (int run = 0; run < 1000 && ended_elsewhere < 5; ++run) {
    int result = 0;
    const auto main_call = [&]() -> TestCoroutine {
      std::vector<int> numbers(8);
      for (Task* const task : spawn_adding(numbers, 5))
        (void)co_await join(task);
      result = 1;
    };
    Scheduler scheduler(workers(4));
    Task& main_task = task_of(main_call());
    int seen = 0;
    scheduler.run_main(main_task, [&](bool is_first_thread) {
      seen = result;
      ended_elsewhere += is_first_thread ? 0 : 1;
    });
    main_task.drop_reference();
    REQUIRE(seen == 1);
  }
  CHECK(ended_elsewhere == 5);
  CHECK(g_reports.load() == before);
}

TEST_CASE("The end of a program looks at detached tasks and cancels them without a report",
          "[race]") {
  const int before = g_reports.load();
  for (int run = 0; run < 300; ++run) {
    std::vector<int> numbers(8);
    const auto main_call = [&]() -> TestCoroutine {
      for (Task* const task : spawn_adding(numbers, 3))
        task->detach();
      co_return;
    };
    Scheduler scheduler(workers(4));
    Task& main_task = task_of(main_call());
    scheduler.run_main(main_task, [](bool /*is_first_thread*/) {});
    main_task.drop_reference();

    // Some end during a look, some while they are cancelled, and some later.
    DetachedTasks& tasks = scheduler.detached_tasks();
    for (int looks = run % 30; looks > 0 && !tasks.list().empty(); --looks)
      sync::give_way();
    tasks.cancel_all();
    REQUIRE(tasks.wait_until_none(sync::now_ns() + 10'000'000'000));
    comes_after(&tasks);
    for (const int number : numbers)
      REQUIRE(number == 3); // cancelling ends waits, and these only yield
  }
  CHECK(g_reports.load() == before);
}

TEST_CASE("More tasks than there can be fibers run and are not reported", "[race]") {
  std::vector<int> numbers(3 * kMostFibers);
  const int reports = reports_of(2, [&]() -> TestCoroutine {
    Semaphore gate(0);
    const auto wait_and_add = [&](int& number) -> TestCoroutine {
      (void)co_await acquire(gate);
      ++number;
      (void)use_stack(2);
    };
    std::vector<Task*> tasks;
    tasks.reserve(numbers.size());
    for (int& number : numbers)
      tasks.push_back(spawn(wait_and_add(number)));
    for (std::size_t i = 0; i < numbers.size(); ++i)
      gate.release();
    for (Task* const task : tasks)
      (void)co_await join(task);
  });
  CHECK(reports == 0);
  CHECK(TaskFiber::was_one_missing());
  for (const int number : numbers)
    REQUIRE(number == 1);
}

TEST_CASE("A thread that a task has caused to start is in no order with the task", "[race]") {
  // The first task changes the number and then starts others, for which the pool starts threads. If
  // these came after the first task, so would all that they run.
  int number = 0;
  const int reports = reports_of(4, [&]() -> TestCoroutine {
    Semaphore go(0);
    const auto wait_and_add = [&]() -> TestCoroutine {
      (void)co_await acquire(go);
      ++number;
    };
    const auto add_and_start = [&]() -> TestCoroutine {
      ++number;
      std::vector<int> own(8);
      for (Task* const task : spawn_adding(own, 20))
        (void)co_await join(task);
    };
    Task* const waits = spawn(wait_and_add());
    Task* const starts = spawn(add_and_start());
    for (int i = 0; i < 100; ++i)
      co_await YieldTurn();
    go.release();
    (void)co_await join(waits);
    (void)co_await join(starts);
  });
  CHECK(reports > 0);
}

TEST_CASE("Whoever frees a task does not race with the one that has woken it", "[race]") {
  // The waker goes on, and nothing that it does later comes before the end of the woken task. Only
  // the waking does, and with it all that the waker has done to the task.
  const int reports = reports_of(2, []() -> TestCoroutine {
    for (int round = 0; round < 20; ++round) {
      Semaphore gate(0);
      const auto wait_for_gate = [&]() -> TestCoroutine {
        std::int64_t waits_since = 0;
        (void)co_await run_operation<AcquireAndLingerOperation>(&waits_since, &gate);
      };
      const auto open_gate = [&]() -> TestCoroutine {
        gate.release();
        for (int i = 0; i < 100; ++i)
          co_await YieldTurn();
      };
      Task* const woken = spawn(wait_for_gate());
      Task* const waker = spawn(open_gate());
      (void)co_await join(woken);
      (void)co_await join(waker);
    }
  });
  CHECK(reports == 0);
}

TEST_CASE("A signal that arrives in another task than the one before is not reported", "[race]") {
  // Both the handler and a failed read use errno, which belongs to the thread and not to a task.
  int requests = -1;
  REQUIRE(watch_stop_requests(requests) == 0);
  const int reports = reports_of(1, [&]() -> TestCoroutine {
    const auto fail_to_read = []() -> TestCoroutine {
      std::array<std::uint8_t, 1> room{};
      REQUIRE(read_now(-1, room) < 0);
      co_return;
    };
    const auto interrupt = []() -> TestCoroutine {
      REQUIRE(std::raise(SIGINT) == 0);
      co_return;
    };
    Task* const reads = spawn(fail_to_read());
    Task* const interrupts = spawn(interrupt());
    (void)co_await join(reads);
    (void)co_await join(interrupts);
  });
  restore_stop_signals();
  ::close(requests);
  CHECK(reports == 0);
}
