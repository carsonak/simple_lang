/// @file
/// @brief State changes of a task. Each one asserts the state it starts from.

#include "task.hpp"

#include <cassert>

namespace slang::rt {

using sync::LockScope;

void Task::drop_reference() noexcept
{
    if (references_.fetch_sub(1, std::memory_order_acq_rel) == 1)
        destroy_task(*this);
}

void Task::begin_running() noexcept
{
    [[maybe_unused]] const TaskState before =
        state_.exchange(TaskState::Running, std::memory_order_acquire);
    assert(before == TaskState::Queued);
}

bool Task::settle_into_wait() noexcept
{
    TaskState expected = TaskState::Running;
    if (state_.compare_exchange_strong(expected, TaskState::Suspended,
                                       std::memory_order_acq_rel,
                                       std::memory_order_acquire))
        return true; // from here on the waker may already be running it
    assert(expected == TaskState::WokenWhileRunning);
    state_.store(TaskState::Running, std::memory_order_relaxed);
    return false;
}

void Task::return_to_queue() noexcept
{
    [[maybe_unused]] const TaskState before =
        state_.exchange(TaskState::Queued, std::memory_order_release);
    assert(before == TaskState::Running);
}

void Task::finish()
{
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

void Task::request_cancel()
{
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

void Task::detach()
{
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

bool Task::begin_wait(WaitRecord& record)
{
    const LockScope scope(lock_);
    assert(current_wait_ == nullptr);
    if (private_.cleanup_depth == 0 && cancel_requested())
        return false;
    current_wait_ = &record;
    return true;
}

void Task::end_wait()
{
    const LockScope scope(lock_);
    current_wait_ = nullptr;
}

void Task::wake_after_claim()
{
    TaskState state = state_.load(std::memory_order_acquire);
    for (;;) {
        assert(state == TaskState::Running || state == TaskState::Suspended);
        const bool has_stopped = state == TaskState::Suspended;
        const TaskState next =
            has_stopped ? TaskState::Queued : TaskState::WokenWhileRunning;
        if (!state_.compare_exchange_weak(state, next, std::memory_order_acq_rel,
                                          std::memory_order_acquire))
            continue;
        if (has_stopped)
            submit(*this, Placement::Next);
        return;
    }
}

bool Task::link_joiner(WaitNode& node)
{
    const LockScope scope(lock_);
    if (state_.load(std::memory_order_relaxed) == TaskState::Done)
        return false;
    assert(joiners_.empty() && "a task handle is used once, so there is one waiter");
    joiners_.append(node);
    return true;
}

void Task::unlink_joiner(WaitNode& node)
{
    const LockScope scope(lock_);
    joiners_.remove(node);
}

void WaitRecord::wake()
{
    if (task_ != nullptr)
        task_->wake_after_claim();
    else
        signal_->wake();
}

} // namespace slang::rt
