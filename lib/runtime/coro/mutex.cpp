/// @file
/// @brief Taking and handing over a Mutex.

#include "mutex.hpp"

#include "lock_order.hpp"

#include "slang/runtime/rt_panic.h"

#include <cassert>

namespace slang::rt {

using sync::LockScope;

bool Mutex::try_acquire()
{
    const LockScope scope(lock_);
    if (is_held_)
        return false;
    is_held_ = true;
    owner_ = current_lock_owner();
    if constexpr (kChecksLockOrder)
        program_lock_order().took_without_waiting(owner_, this);
    return true;
}

bool Mutex::acquire_or_link(WaitNode& node)
{
    bool waits_for_itself = false;
    {
        const LockScope scope(lock_);
        if (!is_held_) {
            is_held_ = true;
            owner_ = node.lock_owner;
            return true;
        }
        waits_for_itself = owner_ == node.lock_owner;
        if (!waits_for_itself)
            waiters_.append(node);
    }
    if (waits_for_itself)
        slang_rt_panic("RT0023", "this coroutine has locked the mutex already");
    return false;
}

void Mutex::unlink(WaitNode& node)
{
    const LockScope scope(lock_);
    waiters_.remove(node);
}

void Mutex::release()
{
    WaitNode* next = nullptr;
    {
        const LockScope scope(lock_);
        assert(is_held_);
        if constexpr (kChecksLockOrder)
            program_lock_order().gave_back(owner_, this);
        next = waiters_.claim_first();
        is_held_ = next != nullptr;
        owner_ = next != nullptr ? next->lock_owner : nullptr;
    }
    if (next != nullptr)
        next->record->wake();
}

bool LockOperation::start(Mutex* mutex)
{
    if (was_cancelled_before())
        return false;
    mutex_ = mutex;
    node_.record = &record_;
    node_.lock_owner = current_lock_owner();
    return !mutex->acquire_or_link(node_) && stop_until_woken();
}

bool LockOperation::finish(Nothing& /*out*/)
{
    if (was_cancelled() && mutex_ != nullptr)
        mutex_->unlink(node_);
    const bool has_it = end();
    if constexpr (kChecksLockOrder)
        if (has_it)
            check_lock_order(mutex_, place());
    return has_it;
}

} // namespace slang::rt
