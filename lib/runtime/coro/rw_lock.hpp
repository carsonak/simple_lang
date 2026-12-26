/// @file
/// @brief `std.sync.RwLock`: several readers, or one writer.
///
/// Writer-starvation freedom holds: a waiting or woken writer blocks new readers.
/// - Readers are admitted in batches by direct handoff whenever no writer holds or waits.
/// - Writers may barge ahead of queued writers while the lock is free (`!has_writer_ &&
///   readers_ == 0`). A woken writer that loses the lock retries at the front; once it has waited
///   for `kPatienceNs`, the write lock is handed directly to it so nobody starves.
///
/// A coroutine that reads must not lock again before it has finished: with a writer waiting in
/// between it would wait for itself. A writer that locks again is found (`RT0023`).
#ifndef SLANG_RUNTIME_CORO_RW_LOCK_HPP
#define SLANG_RUNTIME_CORO_RW_LOCK_HPP

#include "lock_order.hpp"
#include "lock_owner.hpp"
#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <algorithm>
#include <cstdint>

namespace slang::rt {

/// @brief What somebody wants the lock for. Kept in WaitNode::index while waiting.
enum class Access : std::uint32_t {
  Read,
  Write
};

/// @brief One lock. See the head of this file.
class RwLock {
public:
  /// @brief How long a waiting writer lets running writers barge before direct handoff.
  static constexpr std::int64_t kPatienceNs = 1'000'000;

  /// @brief Takes it, or waits for it.
  /// @param node Node in no list, with its Access in `index` and its lock_owner.
  /// @param waits_since When a writer began to wait, if woken before without getting the lock; 0
  ///        the first time (and always 0 for readers).
  /// @return Whether the caller has it now; else @p node is linked.
  [[nodiscard]] bool acquire_or_link(WaitNode& node, std::int64_t waits_since = 0)
      SLANG_EXCLUDES(lock_);
  /// @brief Lets a woken writer check whether it received or can now take the write lock.
  /// @param node Its node, no longer in `waiters_`.
  /// @return Whether it holds the write lock now.
  [[nodiscard]] bool take_when_woken(const WaitNode& node) SLANG_EXCLUDES(lock_);
  /// @brief Takes a waiter out whose operation was cancelled, and lets in those that only it kept
  ///        waiting.
  /// @param node Node given to acquire_or_link().
  void unlink(WaitNode& node) SLANG_EXCLUDES(lock_);
  /// @brief Fast non-blocking acquire for `read()`/`write()` before entering the suspending path.
  ///
  /// Always returns `false` under `--race` (`kChecksLockOrder`) so lock-order checks run.
  /// @param access What for.
  /// @return Whether the caller has it now.
  [[nodiscard]] bool try_acquire_fast(Access access) SLANG_EXCLUDES(lock_);
  /// @brief Takes it when that needs no waiting.
  /// @param access What for.
  /// @return Whether the caller has it now.
  [[nodiscard]] bool try_acquire(Access access) SLANG_EXCLUDES(lock_);
  /// @brief Gives it back.
  /// @param access What it was taken for.
  void release(Access access) SLANG_EXCLUDES(lock_);

  /// @brief The coroutine that writes, for reports.
  /// @return A reference to no task when nobody writes, or a thread does.
  [[nodiscard]] TaskReference writing_task() const SLANG_EXCLUDES(lock_) {
    const sync::LockScope scope(lock_);
    return task_of(writer_);
  }

private:
  void take(Access access, LockOwner owner) SLANG_REQUIRES(lock_);
  /// Lets in from the front of the list whoever fits. Every change that can make room ends with
  /// this.
  [[nodiscard]] WaitNode* admit_waiters() SLANG_REQUIRES(lock_);

  mutable sync::Lock lock_;
  std::uint32_t readers_ SLANG_GUARDED_BY(lock_) = 0;
  bool has_writer_ SLANG_GUARDED_BY(lock_) = false;
  LockOwner writer_ SLANG_GUARDED_BY(lock_) = nullptr;
  bool has_woken_writer_ SLANG_GUARDED_BY(lock_) =
      false; ///< woken writer not yet past take_when_woken()
  WaitList waiters_ SLANG_GUARDED_BY(lock_);
};

/// @brief `l.read()` and `l.write()`.
/// @tparam kAccess Which of the two.
template <Access kAccess> class RwLockOperation : public WaitOperation {
public:
  using WaitOperation::WaitOperation;
  static constexpr WaitKind kKind = WaitKind::RwLock; ///< for reports

  /// @brief Starts waiting for a read lock.
  /// @param lock Lock that the caller keeps alive.
  /// @return Whether the caller has to stop.
  [[nodiscard]] bool start(RwLock* lock)
    requires(kAccess == Access::Read)
  {
    if (was_cancelled_before())
      return false;
    rw_lock_ = lock;
    node_.record = &record_;
    node_.lock_owner = current_lock_owner();
    node_.index = static_cast<std::uint32_t>(Access::Read);
    return !lock->acquire_or_link(node_, 0) && stop_until_woken();
  }

  /// @brief Ends waiting for a read lock; the caller has it unless cancelled.
  /// @return False when cancelled.
  [[nodiscard]] bool finish(Nothing& /*out*/)
    requires(kAccess == Access::Read)
  {
    if (was_cancelled() && rw_lock_ != nullptr)
      rw_lock_->unlink(node_);
    const bool has_it = end();
    if constexpr (kChecksLockOrder)
      if (has_it)
        check_lock_order(rw_lock_, place());
    return has_it;
  }

  /// @brief Starts waiting for a write lock.
  /// @param lock Lock that the caller keeps alive.
  /// @param waits_since What the last try returned; 0 for the first try.
  /// @return Whether the caller has to stop.
  [[nodiscard]] bool start(RwLock* lock, std::int64_t waits_since = 0)
    requires(kAccess == Access::Write)
  {
    if (was_cancelled_before())
      return false;
    rw_lock_ = lock;
    node_.record = &record_;
    node_.lock_owner = current_lock_owner();
    node_.index = static_cast<std::uint32_t>(Access::Write);
    if (lock->acquire_or_link(node_, waits_since))
      return false;
    // The simulator's clock starts at 0, which says here that nobody has waited.
    waits_since_ = waits_since != 0 ? waits_since : std::max<std::int64_t>(sync::now_ns(), 1);
    return stop_until_woken();
  }

  /// @brief Ends waiting for a write lock.
  /// @param waits_since Set to 0 when the caller holds the write lock, else what the next try
  /// needs.
  /// @return False when cancelled.
  [[nodiscard]] bool finish(std::int64_t& waits_since)
    requires(kAccess == Access::Write)
  {
    if (was_cancelled() && rw_lock_ != nullptr)
      rw_lock_->unlink(node_);
    const bool has_waited = waits_since_ != 0;
    if (!end())
      return false;
    const bool has_it = !has_waited || rw_lock_->take_when_woken(node_);
    waits_since = has_it ? 0 : waits_since_;
    if constexpr (kChecksLockOrder)
      if (has_it)
        check_lock_order(rw_lock_, place());
    return true;
  }

private:
  RwLock* rw_lock_ = nullptr;
  std::int64_t waits_since_ = 0; ///< 0 while nobody had to wait (write path only)
  WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_RW_LOCK_HPP
