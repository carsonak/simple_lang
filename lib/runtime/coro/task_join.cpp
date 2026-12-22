/// @file
/// @brief Waiting until a task is done.

#include "task_join.hpp"

namespace slang::rt {

bool JoinOperation::start(Task* target)
{
    if (!begin())
        return false;
    target_ = target;
    node_.record = &record_;
    if (target->link_joiner(node_))
        return true;
    return !claim_for_itself();
}

bool JoinOperation::finish(Nothing& /*out*/)
{
    if (target_ != nullptr)
        target_->unlink_joiner(node_);
    return end();
}

} // namespace slang::rt
