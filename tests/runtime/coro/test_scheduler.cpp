/// @file
/// @brief The scheduler's promises: no ready task is forgotten, everybody gets a turn, a blocked
///        worker is made up for.

#include "coroutine_fixture.hpp"
#include "explore.hpp"
#include "scheduler_alone.hpp"
#include "semaphore.hpp"
#include "wait_source_check.hpp"

#include <catch2/catch_test_macros.hpp>

namespace slang::rt::test {
namespace {

/// Keeps its worker without waiting, as a call into C would, until another task ran.
TestCoroutine block_until(sync::Signal& signal) {
  const BlockingScope makes_up_for_this_worker;
  signal.sleep();
  co_return;
}

TestCoroutine wake_up(sync::Signal& signal) {
  signal.wake();
  co_return;
}

TEST_CASE("A blocked worker does not keep ready tasks from running", "[coro][sim]") {
  sim::explore("scheduler: blocking call", scheduler_search(), [] {
    run_program(simulated_workers(1), []() -> TestCoroutine {
      // The task started last runs first, so in one of these orders the other one is queued before
      // the worker blocks, and in the other one after.
      const bool blocks_first = sim::choose(2) == 0;
      sync::Signal signal;
      Task* const first = spawn(blocks_first ? wake_up(signal) : block_until(signal));
      Task* const second = spawn(blocks_first ? block_until(signal) : wake_up(signal));
      SIM_CHECK(co_await join(first));
      SIM_CHECK(co_await join(second));
    });
  });
}

/// Meets the other tasks while it keeps its worker, which the scheduler is not told. So it ends
/// only when all of them run at the same time.
TestCoroutine meet(sync::Atomic<int>& missing, sync::Signal& mine, sync::Signal* all, int count) {
  if (missing.fetch_sub(1) == 1)
    for (int i = 0; i < count; ++i)
      all[i].wake();
  mine.sleep();
  co_return;
}

/// Starts as many tasks as there are workers.
/// @tparam kCount How many.
template <int kCount> TestCoroutine all_at_once() {
  sync::Atomic<int> missing{kCount};
  sync::Signal signals[kCount];
  Task* tasks[kCount];
  for (int i = 0; i < kCount; ++i)
    tasks[i] = spawn(meet(missing, signals[i], signals, kCount));
  for (Task* const task : tasks)
    SIM_CHECK(co_await join(task));
}

/// A worker that has just ended a task steals two that have to meet. It must tell the other worker,
/// which may have looked at the queues while the two were on their way.
TestCoroutine pair_is_stolen() {
  sync::Atomic<int> missing{2};
  sync::Signal signals[2];
  sync::Signal is_queued;
  sync::Signal unused;
  // Keeps the thief busy until there is something to steal: a worker that looks for work passes it
  // on by another rule.
  const auto keep_busy = [](sync::Signal& until) -> TestCoroutine {
    until.sleep();
    co_return;
  };
  Task* const tasks[] = {spawn(keep_busy(is_queued)), spawn(meet(missing, signals[0], signals, 2)),
                         spawn(meet(missing, signals[1], signals, 2)), spawn(wake_up(unused))};
  is_queued.wake();
  for (Task* const task : tasks)
    SIM_CHECK(co_await join(task));
}

TEST_CASE("Ready tasks run at the same time while there are workers", "[coro][sim]") {
  sim::explore("scheduler: two at once", scheduler_search(),
               [] { run_program(simulated_workers(2), all_at_once<2>); });
  sim::Options deeper = scheduler_search();
  deeper.max_preemptions = 3;
  sim::explore("scheduler: pair is stolen", deeper,
               [] { run_program(simulated_workers(2), pair_is_stolen); });
  sim::explore("scheduler: three at once", scheduler_search(),
               [] { run_program(simulated_workers(3), all_at_once<3>); });
}

TEST_CASE("A task that yields lets every other one run first", "[coro][sim]") {
  sim::explore("scheduler: yield is fair", scheduler_search(), [] {
    run_program(simulated_workers(1), [&]() -> TestCoroutine {
      return []() -> TestCoroutine {
        bool has_run = false;
        const auto set = [](bool& flag) -> TestCoroutine {
          flag = true;
          co_return;
        };
        Task* const task = spawn(set(has_run));
        int turns = 0;
        while (!has_run) {
          SIM_CHECK(++turns < 3);
          co_await YieldTurn();
        }
        SIM_CHECK(co_await join(task));
      }();
    });
  });
}

TEST_CASE("Tasks woken by a plain thread run", "[coro][sim]") {
  g_process_threads = 100; // so that the scheduler knows of the thread below
  sim::explore("scheduler: wake from outside", scheduler_search(), [] {
    run_program(simulated_workers(2), []() -> TestCoroutine {
      Semaphore semaphore(0);
      sync::Thread outside;
      (void)outside.start([](void* s) { static_cast<Semaphore*>(s)->release(); }, &semaphore, 0);
      std::int64_t waits_since = 0;
      const bool has_it =
          co_await run_operation<AcquireOperation>(&waits_since, &semaphore, waits_since);
      SIM_CHECK(has_it);
      outside.join(); // the scheduler must outlive its call
    });
  });
  g_process_threads = 0;
}

/// Yields all the time, as tasks do that compute, and counts its turns while somebody else is
/// ready.
TestCoroutine compute(const sync::Atomic<bool>& is_ready, const bool& has_run) {
  int turns = 0;
  while (!has_run) {
    if (is_ready.load())
      SIM_CHECK(++turns < 4);
    co_await YieldTurn();
  }
}

TEST_CASE("Tasks that compute do not hold up one that a plain thread wakes", "[coro][sim]") {
  g_process_threads = 100; // so that the scheduler knows of the thread below
  sim::explore("scheduler: computing beside a sleeper", scheduler_search(), [] {
    run_program(simulated_workers(1), []() -> TestCoroutine {
      Semaphore semaphore(0);
      sync::Atomic<bool> is_ready{false};
      bool has_run = false;
      Task* const tasks[] = {spawn(compute(is_ready, has_run)), spawn(compute(is_ready, has_run))};
      struct Shared {
        Semaphore& semaphore;
        sync::Atomic<bool>& is_ready;
      } shared{semaphore, is_ready};
      sync::Thread outside;
      const auto release = [](void* s) {
        static_cast<Shared*>(s)->semaphore.release();
        static_cast<Shared*>(s)->is_ready.store(true);
      };
      (void)outside.start(release, &shared, 0);
      std::int64_t waits_since = 0;
      SIM_CHECK(co_await run_operation<AcquireOperation>(&waits_since, &semaphore, waits_since));
      has_run = true;
      for (Task* const task : tasks)
        SIM_CHECK(co_await join(task));
      outside.join(); // the scheduler must outlive its call
    });
  });
  g_process_threads = 0;
}

TEST_CASE("A plain thread that wakes a task and ends leaves no deadlock", "[coro][sim]") {
  sim::explore("scheduler: last wake from outside", scheduler_search(), [] {
    g_process_threads = 2;
    run_program(simulated_workers(1), []() -> TestCoroutine {
      Semaphore semaphore(0);
      sync::Thread outside;
      const auto release_and_end = [](void* s) {
        static_cast<Semaphore*>(s)->release();
        g_process_threads = 1;
      };
      (void)outside.start(release_and_end, &semaphore, 0);
      std::int64_t waits_since = 0;
      SIM_CHECK(co_await run_operation<AcquireOperation>(&waits_since, &semaphore, waits_since));
      outside.join(); // the scheduler must outlive its call
    });
    g_process_threads = 0;
  });
}

/// Work that spreads: each call starts two more.
TestCoroutine tree(int depth, sync::Atomic<int>& leaves) {
  if (depth == 0) {
    leaves.fetch_add(1);
    co_return;
  }
  Task* const left = spawn(tree(depth - 1, leaves));
  Task* const right = spawn(tree(depth - 1, leaves));
  SIM_CHECK(co_await join(left));
  SIM_CHECK(co_await join(right));
}

TEST_CASE("No task is lost between three workers", "[coro][sim]") {
  sim::explore("scheduler: tree", scheduler_search(), [] {
    sync::Atomic<int> leaves{0};
    run_program(simulated_workers(3), [&] { return tree(2, leaves); });
    SIM_CHECK(leaves.load() == 4);
  });
}

TEST_CASE("The monitor replaces a worker that is stuck", "[coro][sim]") {
  sim::explore("scheduler: monitor", scheduler_search(), [] {
    SchedulerSettings settings = simulated_workers(1);
    settings.has_monitor = true;
    run_program(settings, [&]() -> TestCoroutine {
      return []() -> TestCoroutine {
        sync::Signal signal;
        // Says nothing about blocking, so only the monitor can notice.
        const auto stuck = [](sync::Signal& s) -> TestCoroutine {
          s.sleep();
          co_return;
        };
        Task* const blocks = spawn(stuck(signal));
        Task* const wakes = spawn(wake_up(signal));
        SIM_CHECK(co_await join(blocks));
        SIM_CHECK(co_await join(wakes));
      }();
    });
  });
}

} // namespace
} // namespace slang::rt::test
