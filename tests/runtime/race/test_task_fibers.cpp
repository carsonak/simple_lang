/// @file
/// @brief What `--race` finds between tasks, and what it must not report.
///
/// Built with ThreadSanitizer, together with the runtime for `--race`. Reports are counted, so a
/// test can expect one, and none decides about the exit status.

#include "coroutine_fixture.hpp"
#include "semaphore.hpp"
#include "task_fiber.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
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

auto acquire(Semaphore& semaphore) {
  return run_operation<AcquireOperation>(static_cast<Nothing*>(nullptr), &semaphore);
}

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
      std::vector<Task*> tasks;
      for (int i = 0; i < 20; ++i)
        tasks.push_back(spawn(add_in_turn()));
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
        std::vector<Task*> tasks;
        for (int& number : numbers)
          tasks.push_back(spawn(add_some(number, 3)));
        for (Task* const task : tasks)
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
      std::vector<Task*> tasks;
      for (int& number : numbers)
        tasks.push_back(spawn(add_some(number, 5)));
      for (Task* const task : tasks)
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
      std::vector<Task*> tasks;
      std::vector<int> own(8);
      for (int& mine : own)
        tasks.push_back(spawn(add_some(mine, 20)));
      for (Task* const task : tasks)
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
