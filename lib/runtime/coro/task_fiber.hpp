/// @file
/// @brief Lets ThreadSanitizer tell tasks apart that run on the same thread, in programs built with
///        `--race`.
///
/// Purpose: to ThreadSanitizer, all that one thread does is in an order. Tasks that take turns on
/// one thread are in none, so it would miss that they change the same variable. It knows *fibers*
/// for this: names under which a thread can act for a while. Each task gets one, and a worker acts
/// under it during the task's turns.
///
/// Each fiber also has a stack of its own. On the shared one of the worker, a task would seem to
/// overwrite variables of another that is in no order with it. The stack is empty between two
/// turns, so nothing else changes: frames, calls and the scheduler are the same as without
/// `--race`.
///
/// What belongs to a thread instead of a task (its Worker, `thread_local` variables, memory kept
/// for reuse) now is used by many fibers in no order. The runtime hides what it does with it, see
/// race_view.hpp, or does without it.
///
/// Fibers are large, so no more than kMostFibers exist at a time. Any further task acts under the
/// name of its worker; two of them on one thread still seem ordered.
#ifndef SLANG_RUNTIME_CORO_TASK_FIBER_HPP
#define SLANG_RUNTIME_CORO_TASK_FIBER_HPP

#include "race_view.hpp"

#include <cstddef>

namespace slang::rt {

class Task;
class Worker;

/// How many tasks at a time are told apart. A busy one takes up to half a megabyte.
inline constexpr std::size_t kMostFibers = 1000;

/// @brief The name and the stack of one task. See the head of this file.
///
/// Without `--race` it is empty and only calls what it is given.
class TaskFiber {
public:
  /// @brief What a worker does with a task in one turn.
  using Turn = void (*)(Worker& worker, Task& task);

  /// @brief Makes the fiber, unless there are too many already. The calling thread starts the task:
  ///        what it has done so far comes before the task.
  /// @param name For reports: the first function of the task.
  /// @param stack_bytes Size of the stack; 0 for that of a new thread.
  void begin([[maybe_unused]] const char* name, [[maybe_unused]] std::size_t stack_bytes) {
#ifdef SLANG_RT_RACE_DETECTOR
    make(name, stack_bytes);
#endif
  }

  /// @brief Calls @p turn under the name of the task and on its stack. For a worker that hides what
  ///        it does; the turn is shown.
  /// @param turn Function to call.
  /// @param worker The calling worker.
  /// @param task The task. It may be gone afterwards, so call this on a copy.
  void run(Turn turn, Worker& worker, Task& task) const {
#ifdef SLANG_RT_RACE_DETECTOR
    if (state_ != nullptr) {
      switch_and_run(turn, worker, task);
      return;
    }
#endif
    const Shown to_race_detector;
    turn(worker, task);
  }

  /// @brief Frees the fiber after the last turn. For the worker, after run() has returned.
  void end() const noexcept {
#ifdef SLANG_RT_RACE_DETECTOR
    free();
#endif
  }

  /// @brief Whether some task got no fiber because there were too many.
  /// @return Always false without `--race`.
  [[nodiscard]] static bool was_one_missing() noexcept;

private:
#ifdef SLANG_RT_RACE_DETECTOR
  struct State;

  void make(const char* name, std::size_t stack_bytes);
  void switch_and_run(Turn turn, Worker& worker, Task& task) const;
  void free() const noexcept;

  State* state_ = nullptr;
#endif
};

#ifndef SLANG_RT_RACE_DETECTOR
inline bool TaskFiber::was_one_missing() noexcept {
  return false;
}
#endif

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_TASK_FIBER_HPP
