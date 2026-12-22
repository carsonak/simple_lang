/// @file
/// @brief Taking and giving back permits.

#include "semaphore.hpp"

namespace slang::rt {

using sync::LockScope;

bool Semaphore::try_acquire()
{
    const LockScope scope(lock_);
    if (permits_ == 0)
        return false;
    --permits_;
    return true;
}

bool Semaphore::acquire_or_link(WaitNode& node)
{
    const LockScope scope(lock_);
    if (permits_ > 0) {
        --permits_;
        return true;
    }
    waiters_.append(node);
    return false;
}

void Semaphore::unlink(WaitNode& node)
{
    const LockScope scope(lock_);
    waiters_.remove(node);
}

void Semaphore::release()
{
    WaitNode* next = nullptr;
    {
        const LockScope scope(lock_);
        next = waiters_.claim_first();
        if (next == nullptr)
            ++permits_;
    }
    if (next != nullptr)
        next->record->wake();
}

bool AcquireOperation::start(Semaphore* semaphore)
{
    if (was_cancelled_before())
        return false;
    semaphore_ = semaphore;
    node_.record = &record_;
    return !semaphore->acquire_or_link(node_) && stop_until_woken();
}

bool AcquireOperation::finish(Nothing& /*out*/)
{
    if (was_cancelled() && semaphore_ != nullptr)
        semaphore_->unlink(node_);
    return end();
}

} // namespace slang::rt
