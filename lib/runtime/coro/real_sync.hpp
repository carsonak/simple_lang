/// @file
/// @brief The primitives of sync_layer.hpp for programs. Include that file instead.
#ifndef SLANG_RUNTIME_CORO_REAL_SYNC_HPP
#define SLANG_RUNTIME_CORO_REAL_SYNC_HPP

#include "../target_constants.hpp"
#include "thread_safety.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <pthread.h>
#include <thread>

namespace slang::rt::sync {

/// @brief A value that threads share without a lock.
template <class T> using Atomic = std::atomic<T>;

/// @brief Mutual exclusion in 4 bytes, since every task and channel has one.
///
/// `std::mutex` takes 40 bytes, which a million waiting tasks would feel, and is not annotated in
/// libstdc++. A thread sleeps only after a short spin: the runtime holds its locks for a few dozen
/// instructions.
class SLANG_CAPABILITY("lock") Lock {
public:
  Lock() = default;
  Lock(const Lock&) = delete;
  Lock& operator=(const Lock&) = delete;
  ~Lock() = default;

  /// @brief Takes the lock, waiting for whoever holds it.
  void acquire() noexcept SLANG_ACQUIRE() {
    std::uint32_t seen = kFree;
    if (!word_.compare_exchange_strong(seen, kHeld, std::memory_order_acquire,
                                       std::memory_order_relaxed))
      acquire_contended();
  }

  /// @brief Takes the lock if nobody holds it.
  /// @return Whether it is held now.
  [[nodiscard]] bool try_acquire() noexcept SLANG_TRY_ACQUIRE(true) {
    std::uint32_t seen = kFree;
    return word_.compare_exchange_strong(seen, kHeld, std::memory_order_acquire,
                                         std::memory_order_relaxed);
  }

  /// @brief Gives the lock back.
  void release() noexcept SLANG_RELEASE() {
    // A sleeper reads the word again after it has announced itself, and `notify_one` looks for
    // sleepers after the change, so no order stronger than for the data is needed here.
    if (word_.exchange(kFree, std::memory_order_release) == kHeldWithSleepers)
      word_.notify_one();
  }

private:
  static constexpr std::uint32_t kFree = 0;
  static constexpr std::uint32_t kHeld = 1;
  static constexpr std::uint32_t kHeldWithSleepers = 2;
  static constexpr int kSpins = 64;

  void acquire_contended() noexcept {
    for (int i = 0; i < kSpins; ++i) {
      std::uint32_t seen = word_.load(std::memory_order_relaxed);
      if (seen == kFree && word_.compare_exchange_weak(seen, kHeld, std::memory_order_acquire,
                                                       std::memory_order_relaxed))
        return;
      pause_in_spin_loop();
    }
    // From here on the word says that somebody sleeps, also when it was this thread that got the
    // lock: one wake too many is harmless, one too few hangs.
    while (word_.exchange(kHeldWithSleepers, std::memory_order_acquire) != kFree)
      word_.wait(kHeldWithSleepers, std::memory_order_relaxed);
  }

  std::atomic<std::uint32_t> word_{kFree};
};

/// @brief Lets one thread sleep until another wakes it.
class Signal {
public:
  /// @brief Sleeps until wake(), or returns at once when it came before.
  void sleep() {
    std::unique_lock lock(mutex_);
    woken_.wait(lock, [this] { return is_set_; });
    is_set_ = false;
  }

  /// @brief Sleeps until wake() or @p deadline_ns, whichever is first.
  /// @param deadline_ns Time by now_ns().
  /// @return Whether wake() ended the sleep.
  bool sleep_until(std::int64_t deadline_ns) {
    const std::chrono::steady_clock::time_point deadline{std::chrono::nanoseconds(deadline_ns)};
    std::unique_lock lock(mutex_);
    const bool woken = woken_.wait_until(lock, deadline, [this] { return is_set_; });
    is_set_ = false;
    return woken;
  }

  /// @brief Ends the current or the next sleep. Several wakes count as one.
  void wake() {
    // Notified under the lock: the sleeper may free this signal once it has it.
    const std::scoped_lock lock(mutex_);
    is_set_ = true;
    woken_.notify_one();
  }

private:
  std::mutex mutex_;
  std::condition_variable woken_;
  bool is_set_ = false;
};

/// @brief A thread of the system. Join it before it goes away.
class Thread {
public:
  /// @brief What a thread runs.
  using Entry = void (*)(void* argument);

  /// @brief Starts @p entry on a new thread.
  /// @param entry Function to run.
  /// @param argument Passed to @p entry.
  /// @param stack_bytes Size of its stack, or 0 for the system's default.
  /// @return Whether the system could start it.
  [[nodiscard]] bool start(Entry entry, void* argument, std::size_t stack_bytes);

  /// @brief The size that the system gives to the stack of a new thread.
  /// @return Bytes; 0 when the system does not tell.
  [[nodiscard]] static std::size_t default_stack_bytes() noexcept;

  /// @brief Waits until the function has returned.
  void join();

private:
  pthread_t handle_{};
};

/// @brief One pointer for each thread, null at first.
/// @tparam T What it points to.
/// @tparam Tag Tells slots of the same type apart.
template <class T, class Tag> class ThreadSlot {
public:
  /// @brief The calling thread's pointer.
  /// @return What this thread stored last, or null.
  static T* get() noexcept {
    return pointer_;
  }

  /// @brief Changes the calling thread's pointer.
  /// @param pointer New value; the slot does not own it.
  static void set(T* pointer) noexcept {
    pointer_ = pointer;
  }

private:
  static inline thread_local T* pointer_ = nullptr;
};

/// @brief Tells running threads apart.
/// @return A 4-byte-aligned address that no other running thread gets (bits 0 and 1 are zero).
inline const void* this_thread() noexcept {
  alignas(4) static thread_local const char kAddress = 0;
  return &kAddress;
}

/// @brief Lets another thread have the processor, if one wants it.
inline void give_way() noexcept {
  std::this_thread::yield();
}

/// @brief Time since some fixed moment.
/// @return Nanoseconds; never less than before.
inline std::int64_t now_ns() noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

} // namespace slang::rt::sync

#endif // SLANG_RUNTIME_CORO_REAL_SYNC_HPP
