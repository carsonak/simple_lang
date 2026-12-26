/// @file
/// @brief Who may enter a RwLock, with writer barging and writer-starvation freedom.

#include "rw_lock.hpp"

#include "slang/runtime/rt_panic.h"

#include <cassert>

namespace slang::rt {

using sync::LockScope;

void RwLock::take(Access access, LockOwner owner) {
  if (access == Access::Read) {
    assert(!has_writer_);
    ++readers_;
    return;
  }
  assert(!has_writer_ && readers_ == 0);
  has_writer_ = true;
  writer_ = owner;
}

WaitNode* RwLock::admit_waiters() {
  if (has_writer_ || has_woken_writer_)
    return nullptr;
  WaitNode* admitted = nullptr;
  WaitNode** end = &admitted;
  const auto is_read = [](const WaitNode& node) {
    return static_cast<Access>(node.index) == Access::Read;
  };
  while (WaitNode* const node = waiters_.claim_first_if(is_read)) {
    ++readers_;
    node->succeeded = true;
    *end = node;
    end = &node->next;
  }
  if (admitted != nullptr || readers_ > 0)
    return admitted;
  while (WaitNode* const node = waiters_.claim_first()) {
    if (is_read(*node)) {
      // A cancelled writer ahead of this reader was skipped; admit the whole leading reader batch.
      ++readers_;
      node->succeeded = true;
      *end = node;
      end = &node->next;
      while (WaitNode* const more = waiters_.claim_first_if(is_read)) {
        ++readers_;
        more->succeeded = true;
        *end = more;
        end = &more->next;
      }
      return admitted;
    }
    if (node->is_impatient) {
      has_writer_ = true;
      writer_ = node->lock_owner;
      node->succeeded = true;
    } else {
      has_woken_writer_ = true;
    }
    node->next = nullptr;
    return node;
  }
  return nullptr;
}

bool RwLock::acquire_or_link(WaitNode& node, std::int64_t waits_since) {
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
      if (access == Access::Read) {
        has_it = !has_writer_ && !has_woken_writer_ && waiters_.empty();
      } else {
        // Writers may barge ahead of patient queued/woken writers, never ahead of an active holder
        // or an impatient handoff.
        has_it = !has_writer_ && readers_ == 0;
      }
      if (has_it) {
        take(access, node.lock_owner);
      } else if (access == Access::Write && waits_since != 0) {
        node.is_impatient = sync::now_ns() - waits_since >= kPatienceNs;
        waiters_.prepend(node);
      } else {
        waiters_.append(node);
      }
    }
  }
  if (waits_for_itself)
    slang_rt_panic("RT0023", "this coroutine has locked the RwLock already");
  wake_all(admitted);
  return has_it;
}

bool RwLock::take_when_woken(const WaitNode& node) {
  const LockScope scope(lock_);
  if (node.succeeded)
    return true;
  assert(has_woken_writer_);
  has_woken_writer_ = false;
  if (has_writer_ || readers_ > 0)
    return false;
  has_writer_ = true;
  writer_ = node.lock_owner;
  return true;
}

void RwLock::unlink(WaitNode& node) {
  WaitNode* admitted = nullptr;
  {
    const LockScope scope(lock_);
    waiters_.remove(node);
    admitted = admit_waiters();
  }
  wake_all(admitted);
}

bool RwLock::try_acquire_fast(Access access) {
  if constexpr (kChecksLockOrder)
    return false;
  return try_acquire(access);
}

bool RwLock::try_acquire(Access access) {
  WaitNode* admitted = nullptr;
  bool has_it = false;
  {
    const LockScope scope(lock_);
    admitted = admit_waiters();
    has_it = access == Access::Read ? (!has_writer_ && !has_woken_writer_ && waiters_.empty())
                                    : (!has_writer_ && readers_ == 0);
    if (has_it) {
      take(access, current_lock_owner());
      if constexpr (kChecksLockOrder)
        program_lock_order().took_without_waiting(current_lock_owner(), this);
    }
  }
  wake_all(admitted);
  return has_it;
}

void RwLock::release(Access access) {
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
