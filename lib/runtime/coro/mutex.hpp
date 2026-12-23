/// @file
/// @brief `std.sync.Mutex`: one coroutine at a time.
///
/// Whoever gives the mutex back leaves it free and wakes the one that waits longest. Until that one
/// runs, a coroutine that is running already may take the mutex. The woken one then waits again, at
/// the front. Once it has waited for `kPatienceNs`, the mutex is handed to it: it owns it before it
/// even runs. So nobody waits forever.
///
/// What always holds:
///  - While the mutex is free and somebody waits, a woken one is on its way (`is_one_woken_`), and
///    looks at the mutex whatever happens to it. So no waiter is forgotten.
///  - Each time that a coroutine waits is a wait of its own, with a new WaitRecord.
///
/// Rejected: always handing it on. As soon as two wait, every turn then needs a switch from one
/// coroutine to another, and the queue never gets shorter: 8 coroutines that only count took 350 ns
/// a turn on one worker, and Go 14.
#ifndef SLANG_RUNTIME_CORO_MUTEX_HPP
#define SLANG_RUNTIME_CORO_MUTEX_HPP

#include "lock_owner.hpp"
#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief The lock of the language, not one of the runtime. See the head of this file.
class Mutex {
public:
  /// @brief How long a waiter lets others go first, as in Go.
  static constexpr std::int64_t kPatienceNs = 1'000'000;

  /// @brief Takes it when it is free.
  /// @return Whether the caller has it now.
  [[nodiscard]] bool try_acquire() SLANG_EXCLUDES(lock_);
  /// @brief Takes it, or waits for it.
  /// @param node Node in no list, with its lock_owner.
  /// @param waits_since When the caller began to wait, if it was woken before and did not get the
  ///        mutex; 0 the first time.
  /// @return Whether the caller has it now; else @p node is linked.
  [[nodiscard]] bool acquire_or_link(WaitNode& node, std::int64_t waits_since)
      SLANG_EXCLUDES(lock_);
  /// @brief Lets a waiter look whether it has the mutex. Every one that release() has woken has to
  ///        call this.
  /// @param node Its node, in no list any more.
  /// @return Whether it has it now. If not, somebody else does, who will wake the next one.
  [[nodiscard]] bool take_when_woken(const WaitNode& node) SLANG_EXCLUDES(lock_);
  /// @brief Takes a waiter out whose operation was cancelled.
  /// @param node Node given to acquire_or_link().
  void unlink(WaitNode& node) SLANG_EXCLUDES(lock_);
  /// @brief Leaves it free and wakes the next one, or hands it to one that has waited long.
  void release() SLANG_EXCLUDES(lock_);

  /// @brief The coroutine that has it, for reports.
  /// @return A reference to no task when it is free, or a thread has it.
  [[nodiscard]] TaskReference holding_task() const SLANG_EXCLUDES(lock_) {
    const sync::LockScope scope(lock_);
    return task_of(owner_);
  }

private:
  mutable sync::Lock lock_;
  bool is_held_ SLANG_GUARDED_BY(lock_) = false;
  LockOwner owner_ SLANG_GUARDED_BY(lock_) = nullptr;
  bool is_one_woken_ SLANG_GUARDED_BY(lock_) = false; ///< and has not called take_when_woken()
  WaitList waiters_ SLANG_GUARDED_BY(lock_);
};

/// @brief One try of `m.lock()`, which repeats it until it has the mutex.
class LockOperation : public WaitOperation {
public:
  using WaitOperation::WaitOperation;
  static constexpr WaitKind kKind = WaitKind::Mutex; ///< for reports
  /// @brief Starts waiting for the mutex.
  /// @param mutex Mutex that the caller keeps alive.
  /// @param waits_since What the last try gave; 0 for the first one.
  /// @return Whether the caller has to stop.
  [[nodiscard]] bool start(Mutex* mutex, std::int64_t waits_since);
  /// @brief Ends waiting.
  /// @param waits_since Set to 0 when the caller has the mutex, else to what the next try needs.
  /// @return False when cancelled.
  [[nodiscard]] bool finish(std::int64_t& waits_since);

private:
  Mutex* mutex_ = nullptr;
  std::int64_t waits_since_ = 0; ///< 0 while nobody had to wait
  WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_MUTEX_HPP
