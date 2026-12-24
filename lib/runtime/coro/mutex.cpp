/// @file
/// @brief Taking and handing over a Mutex.

#include "mutex.hpp"

#include "lock_order.hpp"

#include "slang/runtime/rt_panic.h"

#include <algorithm>
#include <cassert>
#include <cstdint>

namespace slang::rt {

using sync::LockScope;

bool Mutex::try_acquire() {
  const LockScope scope(lock_);
  if (is_held_)
    return false;
  is_held_ = true;
  owner_ = current_lock_owner();
  if constexpr (kChecksLockOrder)
    program_lock_order().took_without_waiting(owner_, this);
  return true;
}

bool Mutex::acquire_or_link(WaitNode& node, std::int64_t waits_since) {
  bool waits_for_itself = false;
  {
    const LockScope scope(lock_);
    if (!is_held_) {
      is_held_ = true;
      owner_ = node.lock_owner;
      return true;
    }
    waits_for_itself = owner_ == node.lock_owner;
    if (waits_since != 0) {
      node.is_impatient = sync::now_ns() - waits_since >= kPatienceNs;
      waiters_.prepend(node);
    } else if (!waits_for_itself) {
      waiters_.append(node);
    }
  }
  if (waits_for_itself)
    slang_rt_panic("RT0023", "this coroutine has locked the mutex already");
  return false;
}

bool Mutex::take_when_woken(const WaitNode& node) {
  const LockScope scope(lock_);
  if (node.succeeded)
    return true;
  is_one_woken_ = false;
  if (is_held_)
    return false;
  is_held_ = true;
  owner_ = node.lock_owner;
  return true;
}

void Mutex::unlink(WaitNode& node) {
  const LockScope scope(lock_);
  waiters_.remove(node);
}

void Mutex::release() {
  WaitNode* next = nullptr;
  {
    const LockScope scope(lock_);
    assert(is_held_);
    if constexpr (kChecksLockOrder)
      program_lock_order().gave_back(owner_, this);
    is_held_ = false;
    owner_ = nullptr;
    // One at a time: a second one could only find out that the first has it.
    if (!is_one_woken_)
      next = waiters_.claim_first();
    if (next != nullptr && next->is_impatient) {
      is_held_ = next->succeeded = true;
      owner_ = next->lock_owner;
    } else if (next != nullptr) {
      is_one_woken_ = true;
    }
  }
  if (next != nullptr)
    next->record->wake();
}

bool LockOperation::start(Mutex* mutex, std::int64_t waits_since) {
  if (was_cancelled_before())
    return false;
  mutex_ = mutex;
  node_.record = &record_;
  node_.lock_owner = current_lock_owner();
  if (mutex->acquire_or_link(node_, waits_since))
    return false;
  // The simulator's clock starts at 0, which says here that nobody has waited.
  waits_since_ = waits_since != 0 ? waits_since : std::max<std::int64_t>(sync::now_ns(), 1);
  return stop_until_woken();
}

bool LockOperation::finish(std::int64_t& waits_since) {
  if (was_cancelled() && mutex_ != nullptr)
    mutex_->unlink(node_);
  const bool has_waited = waits_since_ != 0;
  if (!end())
    return false;
  const bool has_it = !has_waited || mutex_->take_when_woken(node_);
  waits_since = has_it ? 0 : waits_since_;
  if constexpr (kChecksLockOrder)
    if (has_it)
      check_lock_order(mutex_, place());
  return true;
}

} // namespace slang::rt
