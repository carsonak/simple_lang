/// @file
/// @brief Taking and giving back permits with barging and 1 ms patience.

#include "semaphore.hpp"

#include <algorithm>
#include <cassert>
#include <cstdint>

namespace slang::rt {

using sync::LockScope;

bool Semaphore::try_acquire() {
  const LockScope scope(lock_);
  if (permits_ == 0)
    return false;
  --permits_;
  return true;
}

bool Semaphore::acquire_or_link(WaitNode& node, std::int64_t waits_since) {
  const LockScope scope(lock_);
  if (permits_ > 0) {
    --permits_;
    return true;
  }
  if (waits_since != 0) {
    node.is_impatient = sync::now_ns() - waits_since >= kPatienceNs;
    waiters_.prepend(node);
  } else {
    waiters_.append(node);
  }
  return false;
}

bool Semaphore::take_when_woken(const WaitNode& node) {
  const LockScope scope(lock_);
  if (node.succeeded)
    return true;
  assert(woken_ > 0);
  --woken_;
  if (permits_ == 0)
    return false;
  --permits_;
  return true;
}

void Semaphore::unlink(WaitNode& node) {
  const LockScope scope(lock_);
  waiters_.remove(node);
}

void Semaphore::release() {
  WaitNode* next = nullptr;
  {
    const LockScope scope(lock_);
    // Wake at most one waiter per available permit so redundant wakeups do not pile up.
    if (woken_ <= permits_)
      next = waiters_.claim_first();
    if (next != nullptr && next->is_impatient) {
      next->succeeded = true;
    } else {
      ++permits_;
      if (next != nullptr)
        ++woken_;
    }
  }
  if (next != nullptr)
    next->record->wake();
}

bool AcquireOperation::start(Semaphore* semaphore, std::int64_t waits_since) {
  if (was_cancelled_before())
    return false;
  semaphore_ = semaphore;
  node_.record = &record_;
  if (semaphore->acquire_or_link(node_, waits_since))
    return false;
  // The simulator's clock starts at 0, which says here that nobody has waited.
  waits_since_ = waits_since != 0 ? waits_since : std::max<std::int64_t>(sync::now_ns(), 1);
  return stop_until_woken();
}

bool AcquireOperation::finish(std::int64_t& waits_since) {
  if (was_cancelled() && semaphore_ != nullptr)
    semaphore_->unlink(node_);
  const bool has_waited = waits_since_ != 0;
  if (!end())
    return false;
  const bool has_it = !has_waited || semaphore_->take_when_woken(node_);
  waits_since = has_it ? 0 : waits_since_;
  return true;
}

} // namespace slang::rt
