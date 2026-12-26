/// @file
/// @brief Barging, 1 ms patience, cancellation, and writer priority for Semaphore and RwLock.

#include "rw_lock.hpp"
#include "semaphore.hpp"
#include "sleep.hpp"
#include "take_mutex.hpp"
#include "wait_source_check.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>

namespace slang::rt::test {
namespace {

/// @brief `co_await sleep_for(ns)`
/// @param duration_ns How long.
/// @return The operation.
auto sleep_for(std::int64_t duration_ns) {
  return run_operation<SleepOperation>(static_cast<Nothing*>(nullptr), duration_ns);
}

/// @brief Takes a permit, notes its turn, and gives it back.
/// @param sem The semaphore.
/// @param turns Guarded turn counter (valid for binary semaphore).
/// @param mine The number of this turn, from 1; 0 when cancelled.
TestCoroutine take_sem_turn(Semaphore& sem, int& turns, int& mine) {
  bool has_it = false;
  co_await take_semaphore(sem, has_it);
  if (!has_it)
    co_return;
  mine = ++turns;
  sem.release();
}

TestCoroutine sem_running_one_goes_on() {
  Semaphore sem(1);
  int turns = 0;
  int waiters_turn = 0;
  SIM_CHECK(sem.try_acquire());
  Task* const waiter = spawn(take_sem_turn(sem, turns, waiters_turn));
  co_await YieldTurn(); // with one worker, the waiter is now queued
  for (int i = 0; i < 5; ++i) {
    sem.release();
    SIM_CHECK(sem.try_acquire()); // waiter was woken, but running coroutine barges
    ++turns;
  }
  sem.release();
  SIM_CHECK(co_await join(waiter));
  SIM_CHECK(waiters_turn == 6);
}

TestCoroutine sem_keeps_its_place() {
  Semaphore sem(1);
  int turns = 0;
  int first_turn = 0;
  int second_turn = 0;
  SIM_CHECK(sem.try_acquire());
  Task* const first = spawn(take_sem_turn(sem, turns, first_turn));
  co_await YieldTurn();
  Task* const second = spawn(take_sem_turn(sem, turns, second_turn));
  co_await YieldTurn();
  sem.release();
  SIM_CHECK(sem.try_acquire());
  co_await YieldTurn(); // first wakes, loses to barger, prepends ahead of second
  sem.release();
  SIM_CHECK(co_await join(first));
  SIM_CHECK(co_await join(second));
  SIM_CHECK(first_turn == 1);
  SIM_CHECK(second_turn == 2);
}

TestCoroutine sem_patient_for_a_while() {
  constexpr std::int64_t kNap = Semaphore::kPatienceNs * 2 / 5;
  Semaphore sem(1);
  int turns = 0;
  int waiters_turn = 0;
  SIM_CHECK(sem.try_acquire());
  Task* const waiter = spawn(take_sem_turn(sem, turns, waiters_turn));
  int in_a_row = 0;
  bool has_it = true;
  while (has_it && waiters_turn == 0 && in_a_row < 20) {
    SIM_CHECK(co_await sleep_for(kNap));
    sem.release();
    has_it = sem.try_acquire();
    ++in_a_row;
  }
  SIM_CHECK(in_a_row < 8);
  if (has_it)
    sem.release();
  SIM_CHECK(co_await join(waiter));
  SIM_CHECK(waiters_turn == 1);
}

TestCoroutine sem_cancelled_when_woken() {
  Semaphore sem(1);
  int turns = 0;
  int cancelled_turn = 0;
  int other_turn = 0;
  SIM_CHECK(sem.try_acquire());
  Task* const cancelled = spawn(take_sem_turn(sem, turns, cancelled_turn));
  Task* const other = spawn(take_sem_turn(sem, turns, other_turn));
  sem.release();
  if (sem.try_acquire())
    sem.release();
  (void)co_await cancel_and_drop(cancelled);
  SIM_CHECK(co_await join(other));
  SIM_CHECK(other_turn > 0);
  SIM_CHECK(sem.try_acquire());
}

TestCoroutine enter_sem_often(Semaphore& sem, sync::Atomic<int>& active, int rounds) {
  for (int i = 0; i < rounds; ++i) {
    bool has_it = false;
    co_await take_semaphore(sem, has_it);
    SIM_CHECK(has_it);
    const int inside = active.fetch_add(1) + 1;
    SIM_CHECK(inside <= 2);
    co_await YieldTurn();
    active.fetch_sub(1);
    sem.release();
  }
}

TestCoroutine sem_two_at_a_time() {
  Semaphore sem(2);
  sync::Atomic<int> active{0};
  Task* const one = spawn(enter_sem_often(sem, active, 2));
  Task* const two = spawn(enter_sem_often(sem, active, 2));
  Task* const three = spawn(enter_sem_often(sem, active, 1));
  SIM_CHECK(co_await join(one));
  SIM_CHECK(co_await join(two));
  SIM_CHECK(co_await join(three));
  SIM_CHECK(active.load() == 0);
}

/// @brief Takes a RwLock for writing, notes its turn, and gives it back.
TestCoroutine take_write_turn(RwLock& lock, int& turns, int& mine) {
  bool has_it = false;
  co_await take_rwlock_write(lock, has_it);
  if (!has_it)
    co_return;
  mine = ++turns;
  lock.release(Access::Write);
}

/// @brief Takes a RwLock for reading, notes its turn, and gives it back.
TestCoroutine take_read_turn(RwLock& lock, int& turns, int& mine) {
  const bool has_it =
      co_await run_operation<RwLockOperation<Access::Read>>(static_cast<Nothing*>(nullptr), &lock);
  if (!has_it)
    co_return;
  mine = ++turns;
  lock.release(Access::Read);
}

TestCoroutine rw_writer_barges() {
  RwLock lock;
  int turns = 0;
  int waiters_turn = 0;
  SIM_CHECK(lock.try_acquire(Access::Write));
  Task* const waiter = spawn(take_write_turn(lock, turns, waiters_turn));
  co_await YieldTurn();
  for (int i = 0; i < 5; ++i) {
    lock.release(Access::Write);
    SIM_CHECK(lock.try_acquire(Access::Write)); // writer barges ahead of woken writer
    ++turns;
  }
  lock.release(Access::Write);
  SIM_CHECK(co_await join(waiter));
  SIM_CHECK(waiters_turn == 6);
}

TestCoroutine rw_writer_keeps_its_place() {
  RwLock lock;
  int turns = 0;
  int first_turn = 0;
  int second_turn = 0;
  SIM_CHECK(lock.try_acquire(Access::Write));
  Task* const first = spawn(take_write_turn(lock, turns, first_turn));
  co_await YieldTurn();
  Task* const second = spawn(take_write_turn(lock, turns, second_turn));
  co_await YieldTurn();
  lock.release(Access::Write);
  SIM_CHECK(lock.try_acquire(Access::Write));
  co_await YieldTurn();
  lock.release(Access::Write);
  SIM_CHECK(co_await join(first));
  SIM_CHECK(co_await join(second));
  SIM_CHECK(first_turn == 1);
  SIM_CHECK(second_turn == 2);
}

TestCoroutine rw_writer_patience() {
  constexpr std::int64_t kNap = RwLock::kPatienceNs * 2 / 5;
  RwLock lock;
  int turns = 0;
  int waiters_turn = 0;
  SIM_CHECK(lock.try_acquire(Access::Write));
  Task* const waiter = spawn(take_write_turn(lock, turns, waiters_turn));
  int in_a_row = 0;
  bool has_it = true;
  while (has_it && waiters_turn == 0 && in_a_row < 20) {
    SIM_CHECK(co_await sleep_for(kNap));
    lock.release(Access::Write);
    has_it = lock.try_acquire(Access::Write);
    ++in_a_row;
  }
  SIM_CHECK(in_a_row < 8);
  if (has_it)
    lock.release(Access::Write);
  SIM_CHECK(co_await join(waiter));
  SIM_CHECK(waiters_turn == 1);
}

TestCoroutine rw_reader_cannot_barge_woken_writer() {
  RwLock lock;
  int turns = 0;
  int writer_turn = 0;
  int reader_turn = 0;
  SIM_CHECK(lock.try_acquire(Access::Write));
  Task* const writer = spawn(take_write_turn(lock, turns, writer_turn));
  co_await YieldTurn(); // writer is queued
  lock.release(Access::Write);
  // Writer is now woken (has_woken_writer_ == true), lock is momentarily free.
  // A reader MUST NOT barge ahead of the woken writer.
  SIM_CHECK(!lock.try_acquire(Access::Read));
  Task* const reader = spawn(take_read_turn(lock, turns, reader_turn));
  SIM_CHECK(co_await join(writer));
  SIM_CHECK(co_await join(reader));
  SIM_CHECK(writer_turn == 1);
  SIM_CHECK(reader_turn == 2);
}

TestCoroutine rw_cancelled_when_woken() {
  RwLock lock;
  int turns = 0;
  int cancelled_turn = 0;
  int reader_turn = 0;
  SIM_CHECK(lock.try_acquire(Access::Write));
  Task* const cancelled = spawn(take_write_turn(lock, turns, cancelled_turn));
  Task* const reader = spawn(take_read_turn(lock, turns, reader_turn));
  lock.release(Access::Write);
  if (lock.try_acquire(Access::Write))
    lock.release(Access::Write);
  (void)co_await cancel_and_drop(cancelled);
  SIM_CHECK(co_await join(reader));
  SIM_CHECK(reader_turn > 0);
  SIM_CHECK(lock.try_acquire(Access::Write));
}

TestCoroutine rw_writer_loop(RwLock& lock, sync::Atomic<int>& readers, sync::Atomic<int>& writers,
                             int rounds) {
  for (int i = 0; i < rounds; ++i) {
    bool has_it = false;
    co_await take_rwlock_write(lock, has_it);
    SIM_CHECK(has_it);
    SIM_CHECK(writers.fetch_add(1) == 0);
    SIM_CHECK(readers.load() == 0);
    co_await YieldTurn();
    SIM_CHECK(readers.load() == 0);
    writers.fetch_sub(1);
    lock.release(Access::Write);
  }
}

TestCoroutine rw_reader_loop(RwLock& lock, sync::Atomic<int>& readers, sync::Atomic<int>& writers,
                             int rounds) {
  for (int i = 0; i < rounds; ++i) {
    SIM_CHECK(co_await run_operation<RwLockOperation<Access::Read>>(static_cast<Nothing*>(nullptr),
                                                                    &lock));
    readers.fetch_add(1);
    SIM_CHECK(writers.load() == 0);
    co_await YieldTurn();
    SIM_CHECK(writers.load() == 0);
    readers.fetch_sub(1);
    lock.release(Access::Read);
  }
}

TestCoroutine rw_exclusive_write_shared_read() {
  RwLock lock;
  sync::Atomic<int> readers{0};
  sync::Atomic<int> writers{0};
  Task* const w1 = spawn(rw_writer_loop(lock, readers, writers, 2));
  Task* const w2 = spawn(rw_writer_loop(lock, readers, writers, 1));
  Task* const r1 = spawn(rw_reader_loop(lock, readers, writers, 2));
  SIM_CHECK(co_await join(w1));
  SIM_CHECK(co_await join(w2));
  SIM_CHECK(co_await join(r1));
  SIM_CHECK(readers.load() == 0);
  SIM_CHECK(writers.load() == 0);
}

} // namespace

TEST_CASE("A running coroutine takes a semaphore permit before a woken one", "[coro][sim]") {
  sim::explore("semaphore: running one goes on", scheduler_search(),
               [] { run_program(simulated_workers(1), sem_running_one_goes_on); });
}

TEST_CASE("A coroutine woken too late for a semaphore stays the first", "[coro][sim]") {
  sim::explore("semaphore: keeps its place", scheduler_search(),
               [] { run_program(simulated_workers(1), sem_keeps_its_place); });
}

TEST_CASE("A semaphore permit is handed to a coroutine that has waited long", "[coro][sim]") {
  for (const std::uint32_t workers : {1U, 2U}) {
    sim::explore("semaphore: patience, " + std::to_string(workers), scheduler_search(),
                 [workers] { run_program(simulated_workers(workers), sem_patient_for_a_while); });
  }
}

TEST_CASE("Cancelling a woken coroutine does not lose a semaphore permit", "[coro][sim]") {
  sim::explore("semaphore: cancelled when woken", scheduler_search(),
               [] { run_program(simulated_workers(2), sem_cancelled_when_woken); });
}

TEST_CASE("A semaphore with two permits lets at most two in at a time", "[coro][sim]") {
  sim::explore("semaphore: two at a time", scheduler_search(),
               [] { run_program(simulated_workers(2), sem_two_at_a_time); });
}

TEST_CASE("A running writer takes a RwLock before a woken writer", "[coro][sim]") {
  sim::explore("rwlock: writer barges", scheduler_search(),
               [] { run_program(simulated_workers(1), rw_writer_barges); });
}

TEST_CASE("A woken writer that loses a RwLock stays the first", "[coro][sim]") {
  sim::explore("rwlock: writer keeps its place", scheduler_search(),
               [] { run_program(simulated_workers(1), rw_writer_keeps_its_place); });
}

TEST_CASE("A RwLock write lock is handed to a writer that has waited long", "[coro][sim]") {
  for (const std::uint32_t workers : {1U, 2U}) {
    sim::explore("rwlock: writer patience, " + std::to_string(workers), scheduler_search(),
                 [workers] { run_program(simulated_workers(workers), rw_writer_patience); });
  }
}

TEST_CASE("A reader cannot barge ahead of a woken RwLock writer", "[coro][sim]") {
  sim::explore("rwlock: reader cannot barge woken writer", scheduler_search(),
               [] { run_program(simulated_workers(1), rw_reader_cannot_barge_woken_writer); });
}

TEST_CASE("Cancelling a woken RwLock writer wakes waiting readers", "[coro][sim]") {
  sim::explore("rwlock: cancelled when woken", scheduler_search(),
               [] { run_program(simulated_workers(2), rw_cancelled_when_woken); });
}

TEST_CASE("A RwLock keeps writers exclusive and readers shared under barging", "[coro][sim]") {
  sim::explore("rwlock: exclusive write shared read", scheduler_search(),
               [] { run_program(simulated_workers(2), rw_exclusive_write_shared_read); });
}

} // namespace slang::rt::test
