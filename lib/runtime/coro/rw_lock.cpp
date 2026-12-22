/// @file
/// @brief Who may enter a RwLock.

#include "rw_lock.hpp"

#include "slang/runtime/rt_panic.h"

#include <cassert>

namespace slang::rt {

using sync::LockScope;

void RwLock::take(Access access, LockOwner owner)
{
    assert(is_free_for(access));
    if (access == Access::Read) {
        ++readers_;
        return;
    }
    has_writer_ = true;
    writer_ = owner;
}

WaitNode* RwLock::admit_waiters()
{
    WaitNode* admitted = nullptr;
    WaitNode** end = &admitted;
    const auto fits = [this](const WaitNode& node) SLANG_UNCHECKED_LOCKING {
        return is_free_for(static_cast<Access>(node.index));
    };
    while (WaitNode* const node = waiters_.claim_first_if(fits)) {
        take(static_cast<Access>(node->index), node->lock_owner);
        *end = node;
        end = &node->next;
    }
    return admitted;
}

bool RwLock::acquire_or_link(WaitNode& node)
{
    const auto access = static_cast<Access>(node.index);
    WaitNode* admitted = nullptr;
    bool has_it = false;
    bool waits_for_itself = false;
    {
        const LockScope scope(lock_);
        waits_for_itself = has_writer_ && writer_ == node.lock_owner;
        if (!waits_for_itself) {
            // Those in the list may have been cancelled, so ask them first.
            admitted = admit_waiters();
            has_it = waiters_.empty() && is_free_for(access);
            if (has_it)
                take(access, node.lock_owner);
            else
                waiters_.append(node);
        }
    }
    if (waits_for_itself)
        slang_rt_panic("RT0023", "this coroutine has locked the RwLock already");
    wake_all(admitted);
    return has_it;
}

void RwLock::unlink(WaitNode& node)
{
    WaitNode* admitted = nullptr;
    {
        const LockScope scope(lock_);
        waiters_.remove(node);
        admitted = admit_waiters();
    }
    wake_all(admitted);
}

bool RwLock::try_acquire(Access access)
{
    const LockScope scope(lock_);
    if (!waiters_.empty() || !is_free_for(access))
        return false;
    take(access, current_lock_owner());
    if constexpr (kChecksLockOrder)
        program_lock_order().took_without_waiting(current_lock_owner(), this);
    return true;
}

void RwLock::release(Access access)
{
    if constexpr (kChecksLockOrder)
        program_lock_order().gave_back(current_lock_owner(), this);
    WaitNode* admitted = nullptr;
    {
        const LockScope scope(lock_);
        if (access == Access::Read) {
            assert(readers_ > 0);
            --readers_;
        } else {
            assert(has_writer_);
            has_writer_ = false;
            writer_ = nullptr;
        }
        admitted = admit_waiters();
    }
    wake_all(admitted);
}

} // namespace slang::rt
