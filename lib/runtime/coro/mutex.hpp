/// @file
/// @brief `std.sync.Mutex`: one coroutine at a time.
///
/// Uncontended locks and barging acquisitions use a single bit-packed pointer-sized atomic state
/// word (`state_`) with zero spinlock overhead:
///  - `0` (`kMutexUnlocked`): free, no waiters.
///  - `owner` (bit 1 clear): held by `owner`, no waiters.
///  - `owner | kMutexWaitersBit`: held by `owner`, waiters or slow path active.
///  - `kMutexWaitersBit` (`owner == 0`, bit 1 set): free for barging while a woken waiter is on
///    its way (`is_one_woken_`) or waiters remain queued.
///
/// Whoever gives the mutex back leaves it free and wakes the one that waits longest. Until that one
/// runs, a coroutine that is running already may take the mutex. The woken one then waits again, at
/// the front. Once it has waited for `kPatienceNs`, the mutex is handed to it: it owns it before it
/// even runs. So nobody waits forever.
///
/// What always holds:
///  - While the mutex is free and somebody waits, a woken one is on its way (`is_one_woken_`), and
///    looks at the mutex whatever happens to it. So no waiter is forgotten.
///  - `kMutexWaitersBit` stays set whenever `waiters_` is non-empty or `is_one_woken_` is true, so
///    the holder's fast-path `release()` fails and enters `release_slow()`.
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

#include <cassert>
#include <cstdint>

namespace slang::rt {

/// @brief Atomic state word value when the mutex is unlocked and has no waiters.
inline constexpr std::uintptr_t kMutexUnlocked = 0;

/// @brief Bit 1 of `Mutex::state_`: set when waiters are queued or a woken waiter is pending.
///
/// Both `Task*` and `sync::this_thread()` are at least 4-byte aligned, and `LockOwner` uses bit 0
/// to distinguish a `Task*` from a thread address, leaving bit 1 free.
inline constexpr std::uintptr_t kMutexWaitersBit = std::uintptr_t{1} << 1;

/// @brief Bit mask extracting the `LockOwner` address bits from `Mutex::state_`.
inline constexpr std::uintptr_t kMutexOwnerMask = ~kMutexWaitersBit;

/// @brief Encodes a non-null `LockOwner` into an uncontended `Mutex::state_` value.
/// @param owner Current lock holder (`current_lock_owner()`).
/// @return Encoded state word with `kMutexWaitersBit` cleared.
[[nodiscard]] inline std::uintptr_t encode_mutex_owner(LockOwner owner) noexcept {
  const auto bits = reinterpret_cast<std::uintptr_t>(owner);
  assert(bits != kMutexUnlocked && (bits & kMutexWaitersBit) == 0);
  return bits;
}

/// @brief Extracts the `LockOwner` stored in @p state (null when unlocked).
/// @param state Raw `Mutex::state_` word.
/// @return Holding `LockOwner`, or `nullptr` if unlocked.
[[nodiscard]] inline LockOwner decode_mutex_owner(std::uintptr_t state) noexcept {
  // NOLINTNEXTLINE(performance-no-int-to-ptr): bit-packed atomic owner pointer + waiters flag
  return reinterpret_cast<LockOwner>(state & kMutexOwnerMask);
}

/// @brief Tells whether @p state has `kMutexWaitersBit` set.
/// @param state Raw `Mutex::state_` word.
/// @return `true` when waiters are queued or a woken waiter is pending.
[[nodiscard]] inline bool mutex_state_has_waiters(std::uintptr_t state) noexcept {
  return (state & kMutexWaitersBit) != 0;
}

/// @brief Encodes @p owner with `kMutexWaitersBit` set.
/// @param owner Current lock holder.
/// @return Encoded state word preserving the waiters flag.
[[nodiscard]] inline std::uintptr_t with_mutex_waiters(LockOwner owner) noexcept {
  return encode_mutex_owner(owner) | kMutexWaitersBit;
}

/// @brief The lock of the language, not one of the runtime. See the head of this file.
class Mutex {
public:
  /// @brief How long a waiter lets others go first, as in Go.
  static constexpr std::int64_t kPatienceNs = 1'000'000;

  /// @brief Fast atomic acquire for `m.lock()` before entering the suspending slow path.
  ///
  /// Always returns `false` under `--race` (`kChecksLockOrder`) so lock-order checks run on every
  /// acquisition.
  /// @return Whether the caller acquired the mutex without waiting.
  [[nodiscard]] bool try_acquire_fast() noexcept;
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
    return task_of(decode_mutex_owner(state_.load(std::memory_order_acquire)));
  }

private:
  /// @brief Slow release path entered when waiters exist or `--race` lock-order checking is active.
  void release_slow() SLANG_EXCLUDES(lock_);

  sync::Atomic<std::uintptr_t> state_{kMutexUnlocked};
  mutable sync::Lock lock_;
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
