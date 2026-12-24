/// @file
/// @brief State changes of a task. Each one asserts the state it starts from.

#include "task.hpp"

#include "race_view.hpp"

#include "slang/runtime/coroutine_layout.h"

#include <cassert>
#include <cstddef>

namespace slang::rt {

using sync::LockScope;

// Compiled code uses these places without asking the runtime.
/// For the places in coroutine_layout.h.
constexpr std::size_t kPointerBytes = sizeof(void*);

static_assert(offsetof(FrameHeader, handle) == SLANG_FRAME_HANDLE);
static_assert(offsetof(FrameHeader, caller) == SLANG_FRAME_CALLER(kPointerBytes));
static_assert(offsetof(FrameHeader, task) == SLANG_FRAME_TASK(kPointerBytes));
static_assert(offsetof(FrameHeader, function_name) == SLANG_FRAME_FUNCTION_NAME(kPointerBytes));
static_assert(offsetof(FrameHeader, callee_was_cancelled) ==
              SLANG_FRAME_CALLEE_WAS_CANCELLED(kPointerBytes));
static_assert(offsetof(FrameHeader, call_line) == SLANG_FRAME_CALL_LINE(kPointerBytes));
static_assert(sizeof(FrameHeader) == SLANG_FRAME_HEADER_BYTES(kPointerBytes));
static_assert(offsetof(Task::Private, frame) == SLANG_TASK_FRAME);
static_assert(offsetof(Task::Private, stop_reason) == SLANG_TASK_STOP_REASON(kPointerBytes));
static_assert(static_cast<int>(StopReason::SwitchFrame) == SLANG_STOP_SWITCH_FRAME);
static_assert(static_cast<int>(StopReason::Yields) == SLANG_STOP_YIELDS);
static_assert(static_cast<int>(StopReason::Ends) == SLANG_STOP_ENDS);

void Task::drop_reference() noexcept {
  if (references_.fetch_sub(1, std::memory_order_acq_rel) == 1)
    destroy_task(*this);
}

void Task::add_reference_to_look() noexcept {
  const Hidden from_race_detector;
  add_reference();
}

void Task::drop_reference_to_look() noexcept {
  bool is_last = false;
  {
    const Hidden from_race_detector;
    is_last = references_.fetch_sub(1, std::memory_order_acq_rel) == 1;
  }
  if (is_last) {
    // Now it is ours, and comes after what those did who gave theirs back.
    (void)references_.load(std::memory_order_acquire);
    destroy_task(*this);
  }
}

void Task::begin_running() noexcept {
  [[maybe_unused]] const TaskState before =
      state_.exchange(TaskState::Running, std::memory_order_acquire);
  assert(before == TaskState::Queued);
  private_.operations_left = kOperationsPerTurn;
}

bool Task::settle_into_wait() noexcept {
  TaskState expected = TaskState::Running;
  if (state_.compare_exchange_strong(expected, TaskState::Suspended, std::memory_order_acq_rel,
                                     std::memory_order_acquire))
    return true; // from here on the waker may already be running it
  assert(expected == TaskState::WokenWhileRunning);
  state_.store(TaskState::Running, std::memory_order_relaxed);
  return false;
}

void Task::return_to_queue() noexcept {
  [[maybe_unused]] const TaskState before =
      state_.exchange(TaskState::Queued, std::memory_order_release);
  assert(before == TaskState::Running);
}

void Task::finish() {
  WaitNode* joiner = nullptr;
  bool is_listed = false;
  {
    const LockScope scope(lock_);
    assert(current_wait_ == nullptr);
    state_.store(TaskState::Done, std::memory_order_release);
    joiner = joiners_.claim_first();
    if (joiner != nullptr)
      joiner->succeeded = true;
    is_listed = is_detached_;
  }
  if (is_listed)
    forget_detached(*this);
  if (joiner != nullptr)
    joiner->record->wake();
  drop_reference();
}

void Task::request_cancel() {
  WaitRecord* ended = nullptr;
  {
    const LockScope scope(lock_);
    cancel_requested_.store(true, std::memory_order_relaxed);
    // The record cannot die while we hold the lock: end_wait() needs it too.
    if (current_wait_ != nullptr && current_wait_->try_cancel())
      ended = current_wait_;
  }
  // We won the claim, so the task stays stopped, and the record alive, until this.
  if (ended != nullptr)
    ended->wake();
}

void Task::detach() {
  bool program_goes_on = true;
  {
    const LockScope scope(lock_);
    if (!is_done()) {
      is_detached_ = true;
      program_goes_on = remember_detached(*this);
    }
  }
  if (!program_goes_on)
    request_cancel();
  drop_reference();
}

bool Task::begin_wait(WaitRecord& record) {
  const LockScope scope(lock_);
  assert(current_wait_ == nullptr);
  if (cancel_requested() && record.try_cancel())
    return false;
  current_wait_ = &record;
  return true;
}

void Task::end_wait() {
  const LockScope scope(lock_);
  current_wait_ = nullptr;
}

void Task::wake_after_claim() {
  comes_before(this); // also when it has not stopped yet and is in no queue
  // This change comes later than what was just said, but still before the task goes on.
  const Hidden from_race_detector;
  TaskState state = state_.load(std::memory_order_acquire);
  for (;;) {
    assert(state == TaskState::Running || state == TaskState::Suspended);
    const bool has_stopped = state == TaskState::Suspended;
    const TaskState next = has_stopped ? TaskState::Queued : TaskState::WokenWhileRunning;
    if (!state_.compare_exchange_weak(state, next, std::memory_order_acq_rel,
                                      std::memory_order_acquire))
      continue;
    if (has_stopped)
      submit(*this, Placement::Next);
    return;
  }
}

bool Task::link_joiner(WaitNode& node) {
  const LockScope scope(lock_);
  if (state_.load(std::memory_order_relaxed) == TaskState::Done)
    return false;
  assert(joiners_.empty() && "a task handle is used once, so there is one waiter");
  joiners_.append(node);
  return true;
}

void Task::unlink_joiner(WaitNode& node) {
  const LockScope scope(lock_);
  joiners_.remove(node);
}

void WaitRecord::wake() {
  if (task_ != nullptr)
    task_->wake_after_claim();
  else
    signal_->wake();
}

} // namespace slang::rt
