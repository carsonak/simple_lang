/// @file
/// @brief Counting and waiting for 0.

#include "wait_group.hpp"

#include "slang/runtime/rt_panic.h"

namespace slang::rt {

using sync::LockScope;

void WaitGroup::add(std::int64_t change)
{
    WaitNode* waiters = nullptr;
    bool is_below_zero = false;
    {
        const LockScope scope(lock_);
        is_below_zero = __builtin_add_overflow(count_, change, &count_) || count_ < 0;
        if (count_ == 0)
            waiters = waiters_.claim_all();
    }
    if (is_below_zero)
        slang_rt_panic("RT0024", "the count of a wait group fell below 0");
    wake_all(waiters);
}

bool WaitGroup::is_zero_or_link(WaitNode& node)
{
    const LockScope scope(lock_);
    if (count_ == 0)
        return true;
    waiters_.append(node);
    return false;
}

void WaitGroup::unlink(WaitNode& node)
{
    const LockScope scope(lock_);
    waiters_.remove(node);
}

bool WaitGroupOperation::start(WaitGroup* group)
{
    if (was_cancelled_before())
        return false;
    group_ = group;
    node_.record = &record_;
    return !group->is_zero_or_link(node_) && stop_until_woken();
}

bool WaitGroupOperation::finish(Nothing& /*out*/)
{
    if (was_cancelled() && group_ != nullptr)
        group_->unlink(node_);
    return end();
}

} // namespace slang::rt
