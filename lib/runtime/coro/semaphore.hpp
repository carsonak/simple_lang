/// @file
/// @brief `std.sync.Semaphore`: a number of permits, with barging and 1 ms patience.
///
/// Whoever gives a permit back leaves it available and wakes the waiter that has waited longest
/// (up to the number of free permits). Until that waiter runs, a running coroutine may take the
/// permit. The woken waiter then retries and waits again at the front; once it has waited for
/// `kPatienceNs`, the permit is handed directly to it so nobody starves.
#ifndef SLANG_RUNTIME_CORO_SEMAPHORE_HPP
#define SLANG_RUNTIME_CORO_SEMAPHORE_HPP

#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief Permits. See the head of this file.
class Semaphore {
public:
  /// @brief How long a waiter lets running coroutines barge before direct handoff.
  static constexpr std::int64_t kPatienceNs = 1'000'000;

  /// @brief A semaphore with free permits.
  /// @param permits How many; below 0 counts as 0.
  explicit Semaphore(std::int64_t permits) noexcept : permits_(permits > 0 ? permits : 0) {}

  /// @brief Takes a permit if there is one.
  /// @return Whether the caller has it now.
  [[nodiscard]] bool try_acquire() SLANG_EXCLUDES(lock_);
  /// @brief Takes a permit, or waits for one.
  /// @param node Node in no list.
  /// @param waits_since When the caller began to wait, if woken before without getting a permit; 0
  ///        the first time.
  /// @return Whether the caller has it now; else @p node is linked.
  [[nodiscard]] bool acquire_or_link(WaitNode& node, std::int64_t waits_since)
      SLANG_EXCLUDES(lock_);
  /// @brief Lets a woken waiter check whether it received or can now take a permit.
  /// @param node Its node, no longer in `waiters_`.
  /// @return Whether it has a permit now. If not, another coroutine barged and will release later.
  [[nodiscard]] bool take_when_woken(const WaitNode& node) SLANG_EXCLUDES(lock_);
  /// @brief Takes a waiter out whose operation was cancelled.
  /// @param node Node given to acquire_or_link().
  void unlink(WaitNode& node) SLANG_EXCLUDES(lock_);
  /// @brief Gives a permit back, waking a waiter or handing directly to an impatient one.
  void release() SLANG_EXCLUDES(lock_);

private:
  sync::Lock lock_;
  std::int64_t permits_ SLANG_GUARDED_BY(lock_);
  std::int64_t woken_ SLANG_GUARDED_BY(lock_) = 0; ///< woken waiters not yet past take_when_woken()
  WaitList waiters_ SLANG_GUARDED_BY(lock_);
};

/// @brief One try of `s.acquire()`, repeated until a permit is obtained.
class AcquireOperation : public WaitOperation {
public:
  using WaitOperation::WaitOperation;
  static constexpr WaitKind kKind = WaitKind::Semaphore; ///< for reports
  /// @brief Starts waiting for a permit.
  /// @param semaphore Semaphore that the caller keeps alive.
  /// @param waits_since What the last try returned; 0 for the first try.
  /// @return Whether the caller has to stop.
  [[nodiscard]] bool start(Semaphore* semaphore, std::int64_t waits_since = 0);
  /// @brief Ends waiting.
  /// @param waits_since Set to 0 when the caller has a permit, else to what the next try needs.
  /// @return False when cancelled.
  [[nodiscard]] bool finish(std::int64_t& waits_since);

private:
  Semaphore* semaphore_ = nullptr;
  std::int64_t waits_since_ = 0; ///< 0 while nobody had to wait
  WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_SEMAPHORE_HPP
