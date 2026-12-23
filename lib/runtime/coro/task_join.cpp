/// @file
/// @brief Waiting for another task.

#include "task_join.hpp"

#include "sleep.hpp"

#include <cstring>

namespace slang::rt {

bool JoinOperation::start(Task* target, void* result)
{
    if (was_cancelled_before())
        return false;
    target_ = target;
    result_ = result;
    node_.record = &record_;
    return target->link_joiner(node_) && stop_until_woken();
}

bool JoinOperation::finish(std::int32_t& has_result)
{
    if (was_cancelled()) {
        if (target_ != nullptr)
            target_->unlink_joiner(node_);
        return end();
    }
    Task::Private& target = target_->private_;
    has_result = target.has_result ? 1 : 0;
    const std::size_t result_bytes = target.block_bytes - sizeof(Task);
    if (target.has_result && result_ != nullptr) {
        if (result_bytes != 0)
            std::memcpy(result_, target_->result(), result_bytes);
        target.has_result = false; // it has moved
    }
    // First the end: whoever looks for a circle of waits follows this one to the target.
    const bool was_not_cancelled = end();
    target_->drop_reference();
    return was_not_cancelled;
}

bool DoneWithinOperation::start(Task* target, std::int64_t duration_ns)
{
    if (was_cancelled_before())
        return false;
    target_ = target;
    if (duration_ns <= 0 || target->is_done())
        return false;
    joiner_.record = &record_;
    if (!target->link_joiner(joiner_))
        return false;
    timer_.record = &record_;
    timer_.index = 1;
    timer_.deadline_ns = deadline_after(duration_ns);
    start_timer(timer_);
    return stop_until_woken();
}

bool DoneWithinOperation::finish(std::int32_t& is_done)
{
    // One of the two has ended the wait, or a cancel: the others are still linked.
    if (joiner_.record != nullptr)
        target_->unlink_joiner(joiner_);
    if (timer_.record != nullptr)
        stop_timer(timer_);
    // A task that ends just when the time is over counts as done.
    is_done = target_ != nullptr && target_->is_done() ? 1 : 0;
    return end();
}

bool done_within_in_thread(Task& target, std::int64_t duration_ns)
{
    if (duration_ns <= 0 || target.is_done())
        return target.is_done();
    sync::Signal signal;
    WaitRecord record(signal);
    WaitNode node;
    node.record = &record;
    if (!target.link_joiner(node))
        return true;
    bool was_woken = false;
    {
        const BlockingScope makes_up_for_this_worker;
        was_woken = signal.sleep_until(deadline_after(duration_ns));
    }
    target.unlink_joiner(node);
    if (!was_woken && !record.try_claim(1))
        signal.sleep(); // the task has ended just now, and its wake is on the way
    return target.is_done();
}

bool DropOperation::start(Task* target)
{
    target_ = target;
    node_.record = &record_;
    target->request_cancel();
    return target->link_joiner(node_) && stop_until_woken();
}

bool DropOperation::finish(Nothing& /*out*/)
{
    if (Task* const task = record_.task())
        --task->private_.cleanup_depth;
    const bool was_not_cancelled = end(); // before the target may be freed, as above
    target_->drop_reference();
    return was_not_cancelled;
}

} // namespace slang::rt
