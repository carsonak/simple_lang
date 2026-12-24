/// @file
/// @brief Who gets a mutex next: a running coroutine may come first, but nobody waits forever.

#include "sleep.hpp"
#include "take_mutex.hpp"
#include "wait_source_check.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

namespace slang::rt::test {
namespace {

/// @brief `co_await sleep_for(ns)`
/// @param duration_ns How long.
/// @return The operation.
auto sleep_for(std::int64_t duration_ns) {
  return run_operation<SleepOperation>(static_cast<Nothing*>(nullptr), duration_ns);
}

/// @brief Takes the mutex, notes it, and gives it back.
/// @param mutex The mutex.
/// @param turns Counts who had it; the mutex guards it.
/// @param mine The number of this turn, from 1; 0 when cancelled.
TestCoroutine take_a_turn(Mutex& mutex, int& turns, int& mine) {
  bool has_it = false;
  co_await take_mutex(mutex, has_it);
  if (!has_it)
    co_return;
  mine = ++turns;
  mutex.release();
}

TestCoroutine running_one_goes_on() {
  Mutex mutex;
  int turns = 0;
  int waiters_turn = 0;
  SIM_CHECK(mutex.try_acquire());
  Task* const waiter = spawn(take_a_turn(mutex, turns, waiters_turn));
  co_await YieldTurn(); // there is one worker, so the other one waits now
  for (int i = 0; i < 5; ++i) {
    mutex.release();
    SIM_CHECK(mutex.try_acquire()); // the waiter was woken, but has not run
    ++turns;
  }
  mutex.release();
  SIM_CHECK(co_await join(waiter));
  SIM_CHECK(waiters_turn == 6);
}

TestCoroutine keeps_its_place() {
  Mutex mutex;
  int turns = 0;
  int first_turn = 0;
  int second_turn = 0;
  SIM_CHECK(mutex.try_acquire());
  Task* const first = spawn(take_a_turn(mutex, turns, first_turn));
  co_await YieldTurn();
  Task* const second = spawn(take_a_turn(mutex, turns, second_turn));
  co_await YieldTurn();
  mutex.release();
  SIM_CHECK(mutex.try_acquire());
  co_await YieldTurn(); // the first one was woken for nothing, and waits again
  mutex.release();
  SIM_CHECK(co_await join(first));
  SIM_CHECK(co_await join(second));
  SIM_CHECK(first_turn == 1);
  SIM_CHECK(second_turn == 2);
}

/// One coroutine takes the mutex again as soon as it has given it back, and keeps it while it
/// sleeps, so that the other one always finds it taken.
TestCoroutine patient_for_a_while() {
  constexpr std::int64_t kNap = Mutex::kPatienceNs * 2 / 5;
  Mutex mutex;
  int turns = 0;
  int waiters_turn = 0;
  SIM_CHECK(mutex.try_acquire());
  Task* const waiter = spawn(take_a_turn(mutex, turns, waiters_turn));
  int in_a_row = 0;
  bool has_it = true;
  while (has_it && waiters_turn == 0 && in_a_row < 20) { // with two workers it may be done already
    SIM_CHECK(co_await sleep_for(kNap));
    mutex.release();
    has_it = mutex.try_acquire();
    ++in_a_row;
  }
  SIM_CHECK(in_a_row < 8); // some naps until it has lost patience, and one to be handed the mutex
  if (has_it)
    mutex.release();
  SIM_CHECK(co_await join(waiter));
  SIM_CHECK(waiters_turn == 1);
}

/// The first waiter is cancelled at any moment, also when it was woken and is to pass the mutex on.
TestCoroutine cancelled_when_woken() {
  Mutex mutex;
  int turns = 0;
  int cancelled_turn = 0;
  int other_turn = 0;
  SIM_CHECK(mutex.try_acquire());
  Task* const cancelled = spawn(take_a_turn(mutex, turns, cancelled_turn));
  Task* const other = spawn(take_a_turn(mutex, turns, other_turn));
  mutex.release();
  if (mutex.try_acquire()) // whoever was woken may have to wait again
    mutex.release();
  (void)co_await cancel_and_drop(cancelled);
  SIM_CHECK(co_await join(other));
  SIM_CHECK(other_turn > 0);
  SIM_CHECK(mutex.try_acquire());
}

/// @brief Is inside alone, although it lets others run there.
/// @param mutex The mutex.
/// @param is_inside Guarded by it.
/// @param rounds How often.
TestCoroutine enter_often(Mutex& mutex, bool& is_inside, int rounds) {
  for (int i = 0; i < rounds; ++i) {
    bool has_it = false;
    co_await take_mutex(mutex, has_it);
    SIM_CHECK(has_it);
    SIM_CHECK(!is_inside);
    is_inside = true;
    co_await YieldTurn();
    is_inside = false;
    mutex.release();
  }
}

TestCoroutine one_at_a_time() {
  Mutex mutex;
  bool is_inside = false;
  Task* const one = spawn(enter_often(mutex, is_inside, 2));
  Task* const two = spawn(enter_often(mutex, is_inside, 2));
  co_await enter_often(mutex, is_inside, 1);
  SIM_CHECK(co_await join(one));
  SIM_CHECK(co_await join(two));
}

} // namespace

TEST_CASE("A running coroutine takes a mutex before a woken one", "[coro][sim]") {
  sim::explore("mutex: running one goes on", scheduler_search(),
               [] { run_program(simulated_workers(1), running_one_goes_on); });
}

TEST_CASE("A coroutine that was woken too late for a mutex stays the first", "[coro][sim]") {
  sim::explore("mutex: keeps its place", scheduler_search(),
               [] { run_program(simulated_workers(1), keeps_its_place); });
}

TEST_CASE("A mutex is handed to a coroutine that has waited long", "[coro][sim]") {
  for (const std::uint32_t workers : {1U, 2U}) {
    sim::explore("mutex: patience, " + std::to_string(workers), scheduler_search(),
                 [workers] { run_program(simulated_workers(workers), patient_for_a_while); });
  }
}

TEST_CASE("Cancelling a woken coroutine does not lose the mutex", "[coro][sim]") {
  sim::explore("mutex: cancelled when woken", scheduler_search(),
               [] { run_program(simulated_workers(2), cancelled_when_woken); });
}

TEST_CASE("A mutex lets one in at a time", "[coro][sim]") {
  sim::explore("mutex: one at a time", scheduler_search(),
               [] { run_program(simulated_workers(2), one_at_a_time); });
}

} // namespace slang::rt::test
