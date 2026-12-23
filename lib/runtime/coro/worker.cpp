/// @file
/// @brief The loop of a worker, its turns, and blocking calls.

#include "worker.hpp"

#include "../rt_unwatched.hpp"
#include "monitor.hpp"
#include "race_view.hpp"
#include "running_calls.hpp"
#include "scheduler.hpp"
#include "task_fiber.hpp"
#include "turn_hooks.hpp"

#include <cassert>
#include <utility>

namespace slang::rt {

namespace {
struct CurrentWorkerTag;
using CurrentWorker = sync::ThreadSlot<Worker, CurrentWorkerTag>;

/// @brief The first two words of every frame of llvm.coro.
struct FrameFunctions {
  void (*resume)(void* handle);  ///< goes on where the function has stopped
  void (*destroy)(void* handle); ///< frees the frame
};

const FrameFunctions& functions_of(const FrameHeader& frame) {
  return *static_cast<const FrameFunctions*>(frame.handle);
}
} // namespace

Worker::Worker(Scheduler& scheduler, std::size_t worker_number) noexcept
    : number(worker_number), scheduler_(scheduler),
      random_state_((scheduler.settings().seed + worker_number + 1) * 0x9e3779b97f4a7c15U) {}

Worker* Worker::current() noexcept {
  return CurrentWorker::get();
}

void Worker::run_thread() {
  comes_before(this); // the tasks that it will run
  const Hidden from_race_detector;
  on_worker_thread_began();
  run_tasks(nullptr);
}

void Worker::run(const sync::Atomic<bool>* leave) {
  comes_before(this); // as in run_thread()
  const Hidden from_race_detector;
  run_tasks(leave);
}

void Worker::run_tasks(const sync::Atomic<bool>* leave) {
  Worker* const before = CurrentWorker::get();
  CurrentWorker::set(this);
  leave_ = leave;
  system_thread_.store(number_of_this_thread(), std::memory_order_relaxed);
  WorkerPool& pool = scheduler_.pool();
  for (std::uint64_t turn = 1; !should_leave() && !pool.is_stopping(); ++turn) {
    Task* const task = pool.is_crowded() ? nullptr : scheduler_.find_task(*this, turn);
    if (task == nullptr) {
      pool.rest(*this);
      continue;
    }
    if (is_searching)
      pool.end_search(*this);
    run_turn(*task);
    if (std::exchange(has_ended_main_, false))
      scheduler_.on_main_ended(*this);
  }
  if (is_searching)
    pool.end_search(*this); // woken for work just when `main` ended
  leave_ = nullptr;
  system_thread_.store(0, std::memory_order_relaxed);
  CurrentWorker::set(before);
}

void Worker::run_turn(Task& task) {
  running_task_.store(&task, std::memory_order_relaxed);
  begin_watch();
  task.begin_running();
  const TaskFiber fiber = task.private_.fiber; // the task may be gone before the fiber can go
  for (bool goes_on = true; goes_on;) {
    on_turn_begins(task);
    fiber.run([](Worker& worker, Task& turn) { worker.run_until_stop(turn); }, *this, task);
    // Only now may another worker go on with it, or its stack would have two users.
    goes_on = false;
    switch (last_stop_) {
    case StopReason::Waits:
      goes_on = !task.settle_into_wait();
      break;
    case StopReason::Yields:
      on_task_yields();
      task.return_to_queue();
      scheduler_.submit(task, Placement::Last);
      break;
    case StopReason::Ends:
      fiber.end();
      break;
    case StopReason::SwitchFrame: // not left for this
      break;
    }
  }
  end_watch();
  running_task_.store(nullptr, std::memory_order_relaxed);
}

void Worker::run_until_stop(Task& task) {
  comes_after(this); // or what the start of the thread has written would seem to be raced for
  comes_after(&task);
  const Task::Private& state = task.private_;
  do {
    const FrameHeader& frame = *state.frame;
    functions_of(frame).resume(frame.handle);
  } while (state.stop_reason == StopReason::SwitchFrame);
  const StopReason reason = state.stop_reason;
  comes_before(&task); // the next turn; after the last look at the task
  {
    const Hidden from_race_detector; // this is the thread's
    last_stop_ = reason;
    has_ended_main_ = reason == StopReason::Ends && state.is_main;
    on_turn_ends(task); // below it may be gone at any moment
  }
  if (reason != StopReason::Ends)
    return;
  // A called function is destroyed by its caller, the first one here.
  const FrameHeader& first = *state.frame;
  functions_of(first).destroy(first.handle);
  task.finish();
}

// Hiding would cost more than the question, which every turn of a loop asks.
SLANG_RT_UNWATCHED bool Worker::should_yield() noexcept {
  const SchedulerSettings& settings = scheduler_.settings();
  if (settings.seed != 0)
    return random() % kChecksPerRandomYield == 0;
  if (settings.has_monitor)
    return yield_requested_.load(std::memory_order_relaxed);
  if (--checks_until_clock_ != 0)
    return false;
  checks_until_clock_ = kChecksPerClock;
  const std::int64_t now = sync::now_ns();
  if (first_check_ns_ == 0) {
    first_check_ns_ = now;
    return false;
  }
  return now - first_check_ns_ >= Monitor::kPeriodNs;
}

void Worker::begin_watch() noexcept {
  turn_number_ += kNextTurn;
  yield_requested_.store(false, std::memory_order_relaxed);
  checks_until_clock_ = kChecksPerClock;
  first_check_ns_ = 0;
  // Relaxed: the monitor compares the word and reads nothing else because of it.
  turn_.store(turn_number_ | kWatched, std::memory_order_relaxed);
}

void Worker::end_watch() {
  if ((turn_.exchange(turn_number_, std::memory_order_relaxed) & kStuck) != 0)
    scheduler_.pool().remove_place();
}

bool Worker::look_at_turn() noexcept {
  std::uint64_t turn = turn_.load(std::memory_order_relaxed);
  if ((turn & kWatched) == 0 || (turn & kStuck) != 0)
    return false;
  if (turn != seen_turn_) {
    seen_turn_ = turn;
    has_asked_to_yield_ = false;
    return false;
  }
  if (!has_asked_to_yield_) {
    // May hit the next turn when this one ends just now. It then yields once for nothing.
    has_asked_to_yield_ = true;
    yield_requested_.store(true, std::memory_order_relaxed);
    return false;
  }
  return turn_.compare_exchange_strong(turn, turn | kStuck, std::memory_order_relaxed);
}

WorkerPool& Worker::pool() noexcept {
  return scheduler_.pool();
}

SLANG_RT_UNWATCHED std::uint64_t Worker::random() noexcept {
  // xorshift64*: a few instructions, and good enough to spread work.
  random_state_ ^= random_state_ >> 12;
  random_state_ ^= random_state_ << 25;
  random_state_ ^= random_state_ >> 27;
  return random_state_ * 0x2545f4914f6cdd1dU;
}

BlockingScope::BlockingScope() : worker_(Worker::current()) {
  if (worker_ != nullptr && worker_->is_in_blocking_call)
    worker_ = nullptr;
  if (worker_ == nullptr)
    return;
  const Hidden from_race_detector;
  worker_->is_in_blocking_call = true;
  worker_->end_watch(); // a blocked worker is made up for here, not by the monitor
  worker_->pool().add_place();
}

BlockingScope::~BlockingScope() {
  if (worker_ == nullptr)
    return;
  const Hidden from_race_detector;
  worker_->pool().remove_place();
  worker_->begin_watch();
  worker_->is_in_blocking_call = false;
}

} // namespace slang::rt
