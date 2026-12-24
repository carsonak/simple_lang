/// @file
/// @brief One thread that runs tasks, and what is private to it.
///
/// What always holds: nobody but the thread itself touches a worker's members, except the atomic
/// ones, which say so. Nothing here is ever taken over by another thread: tasks sit in the
/// scheduler's queues, not here.
///
/// A *turn* is the time from taking a task to its next stop. The monitor watches turns through one
/// atomic word, in which a turn has a number, so that a late look at an old turn cannot be mistaken
/// for the present one.
#ifndef SLANG_RUNTIME_CORO_WORKER_HPP
#define SLANG_RUNTIME_CORO_WORKER_HPP

#include "frame_memory.hpp"
#include "sync_layer.hpp"
#include "task.hpp"

#include <cstddef>
#include <cstdint>

namespace slang::rt {

class Scheduler;
class WorkerPool;

/// @brief One thread of the pool. See the head of this file.
class Worker {
public:
  /// @brief A worker without a thread.
  /// @param scheduler Owner of the queues.
  /// @param number Its number in the pool, from 0.
  Worker(Scheduler& scheduler, std::size_t number) noexcept;

  /// @brief The worker that the calling thread is.
  /// @return Null on a thread that runs no tasks.
  [[nodiscard]] static Worker* current() noexcept;

  /// @brief Runs tasks on the calling thread until @p leave is true or the pool stops.
  /// @param leave Set by others together with WorkerPool::wake(), or null.
  void run(const sync::Atomic<bool>* leave);
  /// @brief The whole life of a thread that the pool has started.
  void run_thread();

  /// @brief Whether run() should return although there may be work.
  /// @return True once its `leave` is set.
  [[nodiscard]] bool should_leave() const noexcept {
    return leave_ != nullptr && leave_->load();
  }

  /// @name For the code of the task that it runs
  /// @{

  /// @brief The task whose turn it is.
  /// @return Null between two turns. From other threads only good for a look.
  [[nodiscard]] Task* running_task() const noexcept {
    return running_task_.load(std::memory_order_relaxed);
  }

  /// @brief Whether the task should let others run now.
  /// @return True when the monitor asked, or by the clock when there is no monitor.
  [[nodiscard]] bool should_yield() noexcept;
  /// @}

  /// @name Watching turns
  /// @{

  /// @brief Starts a turn, or goes on with it after a blocking call.
  void begin_watch() noexcept;
  /// @brief Ends the present turn, and gives back the place that it had caused by being stuck.
  void end_watch();

  /// @brief Whether the monitor has found the present turn stuck. For any thread.
  /// @return True until the turn ends.
  [[nodiscard]] bool is_stuck() const noexcept {
    return (turn_.load(std::memory_order_relaxed) & kStuck) != 0;
  }

  /// @brief One look of the monitor.
  ///
  /// The first look at a turn remembers it, the second asks it to yield, the third finds the worker
  /// stuck. For the monitor's thread only.
  /// @return True when it was found stuck just now, so that a place has to be added.
  [[nodiscard]] bool look_at_turn() noexcept;

  /// @}

  /// @brief The system's number of its thread. Any thread.
  /// @return As number_of_this_thread(), or 0 while it does not run.
  [[nodiscard]] std::int64_t system_thread() const noexcept {
    return system_thread_.load(std::memory_order_relaxed);
  }

  /// @brief The pool that it belongs to.
  /// @return The scheduler's pool.
  [[nodiscard]] WorkerPool& pool() noexcept;

  /// @brief The next random number of this worker.
  /// @return Any 64 bits.
  std::uint64_t random() noexcept;

  FrameMemory frame_memory;         ///< for the running code; only this thread
  sync::Signal signal;              ///< what it sleeps on; the pool wakes it
  sync::Thread thread;              ///< only when has_own_thread
  bool has_own_thread = false;      ///< false for the thread of `main`
  bool is_searching = false;        ///< changed by the worker, or while it sleeps
  bool is_in_blocking_call = false; ///< only this thread
  const std::size_t number;         ///< its number in the pool; also picks its lane

private:
  /// Between two looks at the clock without a monitor.
  static constexpr std::uint32_t kChecksPerClock = 64;
  /// With a seed, one check in so many yields.
  static constexpr std::uint64_t kChecksPerRandomYield = 8;
  static constexpr std::uint64_t kWatched = 1;
  static constexpr std::uint64_t kStuck = 2;
  static constexpr std::uint64_t kNextTurn = 4;

  void run_tasks(const sync::Atomic<bool>* leave);
  void run_turn(Task& task);
  /// @brief The part of a turn that is the task's: runs it until it stops. After its last stop, it
  ///        also ends the task, which is gone then.
  /// @param task The task.
  void run_until_stop(Task& task);

  Scheduler& scheduler_;
  const sync::Atomic<bool>* leave_ = nullptr;
  sync::Atomic<Task*> running_task_{nullptr};   // read by others for reports only
  sync::Atomic<std::int64_t> system_thread_{0}; // the same
  // NOLINTNEXTLINE(modernize-use-default-member-init): depends on what the constructor gets
  std::uint64_t random_state_;
  StopReason last_stop_ = StopReason::Ends; // why the turn that is just over has ended
  bool has_ended_main_ = false;             // in that turn

  std::uint32_t checks_until_clock_ = kChecksPerClock; // only without a monitor
  std::int64_t first_check_ns_ = 0;                    // the same

  std::uint64_t turn_number_ = 0;             // in steps of kNextTurn
  sync::Atomic<std::uint64_t> turn_{0};       // the number with the two bits above
  sync::Atomic<bool> yield_requested_{false}; // set by the monitor
  std::uint64_t seen_turn_ = 0;               // the monitor's
  bool has_asked_to_yield_ = false;           // the monitor's
};

/// @brief Gives the worker's place to another while a call may block.
///
/// Safe on any thread and inside another one: only the outermost on a worker counts.
class BlockingScope {
public:
  BlockingScope();
  ~BlockingScope();
  BlockingScope(const BlockingScope&) = delete;
  BlockingScope& operator=(const BlockingScope&) = delete;

private:
  Worker* worker_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_WORKER_HPP
