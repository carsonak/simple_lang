/// @file
/// @brief One wait of one coroutine (or plain thread), for one or several things.
///
/// Purpose: everything that can be waited for (a task, a channel, a lock, a timer) uses this
/// record, so there is one place where "who ends this wait" is decided.
///
/// What always holds:
///  - A wait ends once. Whoever turns the record from open to claimed ends it, and must wake the
///    waiter afterwards. Everybody else backs off.
///  - A node is in a list only under the lock of the thing whose list it is.
///  - The record and its nodes lie in the waiter's frame. They may die only after every node has
///    left its list; the destructor checks that.
///
/// Rejected: a flag in the task instead of a record. A late waker of an earlier wait could then end
/// the next one.
#ifndef SLANG_RUNTIME_CORO_WAIT_RECORD_HPP
#define SLANG_RUNTIME_CORO_WAIT_RECORD_HPP

#include "sync_layer.hpp"

#include <cassert>
#include <cstdint>

namespace slang::rt {

class Task;
class WaitRecord;

/// @brief Whether cancelling the waiter may end its wait.
enum class Cancellable : std::uint8_t {
  No, ///< destructors run to their end, and so do the waits in them
  Yes,
};

/// @brief The place of a record in the list of one thing that is waited for, or in a TimerHeap.
///        Every waiting frame has at least one, so what is never needed at the same time shares its
///        room.
struct WaitNode {
  /// Where a timer is.
  struct TimerPlace {
    std::uint32_t heap;     ///< which one; set by OutsideEvents
    std::uint32_t position; ///< in the heap; its lock guards it
  };

  union {
    WaitNode* previous = nullptr; ///< in a list
    TimerPlace timer_place;       ///< in a heap
  };

  WaitNode* next = nullptr;     ///< in a list, or in a chain of those to wake
  WaitRecord* record = nullptr; ///< the wait that it is part of

  union {
    void* value = nullptr;    ///< where a value comes from or goes to, in the waiter's frame
    const void* lock_owner;   ///< for locks instead: who will hold it, see lock_owner.hpp
    std::int64_t deadline_ns; ///< for timers instead: time by sync::now_ns()
  };

  std::uint32_t index = 0;   ///< which of the record's things this is, for `select`
  bool is_linked = false;    ///< guarded by the lock of the list
  bool succeeded = false;    ///< a value was passed; false: the thing has ended
  bool is_impatient = false; ///< for a Mutex: hand it over instead of letting others go first
};

/// @brief One wait. See the head of this file.
class WaitRecord {
public:
  /// @brief A wait of a coroutine.
  /// @param task Coroutine that waits.
  /// @param cancellable Whether cancelling @p task may end the wait.
  WaitRecord(Task& task, Cancellable cancellable) noexcept
      : task_(&task), cancellable_(cancellable) {}

  /// @brief A wait of a plain thread, which cannot be cancelled.
  /// @param signal Signal that this thread sleeps on. Not a member, since it is large and nearly
  ///        every record belongs to a coroutine.
  explicit WaitRecord(sync::Signal& signal) noexcept
      : signal_(&signal), cancellable_(Cancellable::No) {}

  WaitRecord(const WaitRecord&) = delete;
  WaitRecord& operator=(const WaitRecord&) = delete;
  ~WaitRecord() = default;

  /// @brief Ends the wait on behalf of the thing with number @p index.
  /// @param index WaitNode::index of the claimer.
  /// @return Whether the caller won and now has to call wake().
  [[nodiscard]] bool try_claim(std::uint32_t index) noexcept {
    return claim(kFirstIndex + index);
  }

  /// @brief Ends the wait because its task was cancelled.
  /// @return Whether the caller won and now has to call wake().
  [[nodiscard]] bool try_cancel() noexcept {
    return cancellable_ == Cancellable::Yes && claim(kCancelled);
  }

  /// @brief Lets the waiter go on. Only for the winner of the claim, once, and the last thing it
  ///        does with the record: the waiter may free it at once.
  void wake();

  /// @brief Whether the wait ended by cancelling.
  /// @return False also while it is open.
  [[nodiscard]] bool was_cancelled() const noexcept {
    return outcome_.load(std::memory_order_acquire) == kCancelled;
  }

  /// @brief Whether nobody has ended the wait yet.
  /// @return True until a claim succeeds.
  [[nodiscard]] bool is_open() const noexcept {
    return outcome_.load(std::memory_order_acquire) == kOpen;
  }

  /// @brief Which thing ended the wait.
  /// @return WaitNode::index of the winner. The wait must have ended, not by cancelling.
  [[nodiscard]] std::uint32_t winner() const noexcept {
    const std::uint32_t outcome = outcome_.load(std::memory_order_acquire);
    assert(outcome >= kFirstIndex);
    return outcome - kFirstIndex;
  }

  /// @brief The coroutine that waits.
  /// @return Null for a plain thread.
  [[nodiscard]] Task* task() const noexcept {
    return task_;
  }

private:
  static constexpr std::uint32_t kOpen = 0;
  static constexpr std::uint32_t kCancelled = 1;
  static constexpr std::uint32_t kFirstIndex = 2;

  bool claim(std::uint32_t outcome) noexcept {
    std::uint32_t expected = kOpen;
    return outcome_.compare_exchange_strong(expected, outcome);
  }

  Task* const task_ = nullptr; // one of these two is set
  sync::Signal* const signal_ = nullptr;
  /// The claim is sequentially consistent, and what the winner passes on besides comes with wake().
  sync::Atomic<std::uint32_t> outcome_{kOpen};
  const Cancellable cancellable_;
};

/// @brief The waiters of one thing, first come first served. Guarded by its lock.
class WaitList {
public:
  WaitList() = default;
  WaitList(const WaitList&) = delete;
  WaitList& operator=(const WaitList&) = delete;

  ~WaitList() {
    assert(first_ == nullptr && "somebody still waits for this");
  }

  /// @brief Puts @p node at the end.
  /// @param node Node in no list.
  void append(WaitNode& node) noexcept {
    assert(!node.is_linked);
    node.previous = last_;
    node.next = nullptr;
    (last_ != nullptr ? last_->next : first_) = &node;
    last_ = &node;
    node.is_linked = true;
  }

  /// @brief Puts @p node at the front, for one that has waited before.
  /// @param node Node in no list.
  void prepend(WaitNode& node) noexcept {
    assert(!node.is_linked);
    node.previous = nullptr;
    node.next = first_;
    (first_ != nullptr ? first_->previous : last_) = &node;
    first_ = &node;
    node.is_linked = true;
  }

  /// @brief Takes @p node out, if it is still in.
  /// @param node Node of this list or of none.
  void remove(WaitNode& node) noexcept {
    if (!node.is_linked)
      return;
    (node.previous != nullptr ? node.previous->next : first_) = node.next;
    (node.next != nullptr ? node.next->previous : last_) = node.previous;
    node.previous = node.next = nullptr;
    node.is_linked = false;
  }

  /// @brief Ends the wait of the first waiter that nobody else has ended yet.
  ///
  /// Waiters whose wait ended elsewhere are taken out on the way; they notice when they come to do
  /// it themselves.
  /// @return Its node, taken out, or null. The caller fills in the value, gives the lock back and
  ///         then calls `node->record->wake()`.
  [[nodiscard]] WaitNode* claim_first() noexcept {
    return claim_first_if([](const WaitNode&) { return true; });
  }

  /// @brief The same, but leaves everybody waiting when the first one does not fit, so that nobody
  ///        overtakes it.
  /// @tparam Fits Asked with a `const WaitNode&`.
  /// @param fits Whether the waiter can go on now.
  /// @return Its node, taken out, or null.
  template <class Fits> [[nodiscard]] WaitNode* claim_first_if(const Fits& fits) noexcept {
    while (first_ != nullptr) {
      WaitNode& node = *first_;
      if (node.record->is_open() && !fits(node))
        return nullptr;
      remove(node);
      if (node.record->try_claim(node.index))
        return &node;
    }
    return nullptr;
  }

  /// @brief Ends the waits of all, for a thing that ends.
  /// @return The first of them, taken out and linked by WaitNode::next, or null. Give the lock
  ///         back, then hand them to wake_all().
  [[nodiscard]] WaitNode* claim_all() noexcept {
    WaitNode* chain = nullptr;
    WaitNode** end = &chain;
    while (WaitNode* const node = claim_first()) {
      *end = node;
      end = &node->next;
    }
    return chain;
  }

  /// @brief Whether nobody is in the list.
  /// @return True when empty; waiters that were cancelled may still be in.
  [[nodiscard]] bool empty() const noexcept {
    return first_ == nullptr;
  }

private:
  WaitNode* first_ = nullptr;
  WaitNode* last_ = nullptr;
};

/// @brief Wakes the waiters that WaitList::claim_all() gave.
/// @param chain First of them, or null.
inline void wake_all(WaitNode* chain) {
  while (chain != nullptr) {
    WaitNode* const next = chain->next; // the node may be gone after the wake
    chain->record->wake();
    chain = next;
  }
}

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_WAIT_RECORD_HPP
