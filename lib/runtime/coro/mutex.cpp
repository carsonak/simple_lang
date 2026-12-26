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

bool Mutex::try_acquire_fast() noexcept {
  if constexpr (kChecksLockOrder)
    return false;
  const std::uintptr_t self = encode_mutex_owner(current_lock_owner());
  std::uintptr_t expected = kMutexUnlocked;
  if (state_.compare_exchange_strong(expected, self, std::memory_order_acquire,
                                     std::memory_order_relaxed)) {
    return true;
  }
  // Barging path: unlocked with waiters bit set (`kMutexWaitersBit -> self | kMutexWaitersBit`).
  while (decode_mutex_owner(expected) == nullptr) {
    const std::uintptr_t desired = self | (expected & kMutexWaitersBit);
    if (state_.compare_exchange_strong(expected, desired, std::memory_order_acquire,
                                       std::memory_order_relaxed)) {
      return true;
    }
  }
  return false;
}

bool Mutex::try_acquire() {
  if constexpr (!kChecksLockOrder)
    return try_acquire_fast();
  const LockScope scope(lock_);
  const LockOwner self = current_lock_owner();
  for (;;) {
    std::uintptr_t cur = state_.load(std::memory_order_acquire);
    if (decode_mutex_owner(cur) != nullptr)
      return false;
    const bool has_waiters = is_one_woken_ || !waiters_.empty();
    const std::uintptr_t desired =
        has_waiters ? with_mutex_waiters(self) : encode_mutex_owner(self);
    if (state_.compare_exchange_strong(cur, desired, std::memory_order_acquire,
                                       std::memory_order_relaxed)) {
      program_lock_order().took_without_waiting(self, this);
      return true;
    }
  }
}

bool Mutex::acquire_or_link(WaitNode& node, std::int64_t waits_since) {
  bool waits_for_itself = false;
  {
    const LockScope scope(lock_);
    for (;;) {
      std::uintptr_t cur = state_.load(std::memory_order_acquire);
      const LockOwner holder = decode_mutex_owner(cur);
      if (holder == nullptr) {
        const bool has_waiters = is_one_woken_ || !waiters_.empty();
        const std::uintptr_t desired = has_waiters ? with_mutex_waiters(node.lock_owner)
                                                   : encode_mutex_owner(node.lock_owner);
        if (state_.compare_exchange_strong(cur, desired, std::memory_order_acquire,
                                           std::memory_order_relaxed)) {
          return true;
        }
        continue;
      }
      if (holder == node.lock_owner) {
        waits_for_itself = true;
        break;
      }
      if (!mutex_state_has_waiters(cur)) {
        if (!state_.compare_exchange_strong(cur, cur | kMutexWaitersBit, std::memory_order_acq_rel,
                                            std::memory_order_relaxed)) {
          continue;
        }
      }
      if (waits_since != 0) {
        node.is_impatient = sync::now_ns() - waits_since >= kPatienceNs;
        waiters_.prepend(node);
      } else {
        waiters_.append(node);
      }
      break;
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
  for (;;) {
    std::uintptr_t cur = state_.load(std::memory_order_acquire);
    if (decode_mutex_owner(cur) != nullptr) {
      if (!waiters_.empty() && !mutex_state_has_waiters(cur)) {
        if (!state_.compare_exchange_strong(cur, cur | kMutexWaitersBit, std::memory_order_acq_rel,
                                            std::memory_order_relaxed)) {
          continue;
        }
      }
      return false;
    }
    const std::uintptr_t desired = waiters_.empty() ? encode_mutex_owner(node.lock_owner)
                                                    : with_mutex_waiters(node.lock_owner);
    if (state_.compare_exchange_strong(cur, desired, std::memory_order_acquire,
                                       std::memory_order_relaxed)) {
      return true;
    }
  }
}

void Mutex::unlink(WaitNode& node) {
  const LockScope scope(lock_);
  waiters_.remove(node);
}

void Mutex::release() {
  if constexpr (!kChecksLockOrder) {
    std::uintptr_t expected = encode_mutex_owner(current_lock_owner());
    if (state_.compare_exchange_strong(expected, kMutexUnlocked, std::memory_order_release,
                                       std::memory_order_relaxed)) {
      return;
    }
  }
  release_slow();
}

void Mutex::release_slow() {
  WaitNode* next = nullptr;
  {
    const LockScope scope(lock_);
    const std::uintptr_t cur = state_.load(std::memory_order_relaxed);
    const LockOwner holder = decode_mutex_owner(cur);
    assert(holder != nullptr);
    if constexpr (kChecksLockOrder)
      program_lock_order().gave_back(holder, this);
    // One at a time: a second one could only find out that the first has it.
    if (!is_one_woken_)
      next = waiters_.claim_first();
    if (next != nullptr && next->is_impatient) {
      next->succeeded = true;
      const std::uintptr_t desired = waiters_.empty() ? encode_mutex_owner(next->lock_owner)
                                                      : with_mutex_waiters(next->lock_owner);
      state_.store(desired, std::memory_order_release);
    } else if (next != nullptr) {
      is_one_woken_ = true;
      state_.store(kMutexWaitersBit, std::memory_order_release);
    } else {
      const std::uintptr_t desired =
          (is_one_woken_ || !waiters_.empty()) ? kMutexWaitersBit : kMutexUnlocked;
      state_.store(desired, std::memory_order_release);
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
