/// @file
/// @brief Waiting for another task.

#include "task_join.hpp"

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
    if (target.has_result && result_ != nullptr) {
        std::memcpy(result_, target_->result(), target.block_bytes - sizeof(Task));
        target.has_result = false; // it has moved
    }
    target_->drop_reference();
    return end();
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
    target_->drop_reference();
    if (Task* const task = record_.task())
        --task->private_.cleanup_depth;
    return end();
}

} // namespace slang::rt
