/// @file
/// @brief What makes tasks ready without another task doing it: the time.
///
/// Purpose: a worker that finds nothing to do can sleep here until something happens
/// outside. One at a time does; it is called the **watcher**, and WorkerPool chooses it.
/// There is no thread that only watches, so a program whose coroutines sleep has no more
/// threads, and a wakeup needs no second switch of threads.
///
/// While every worker is busy nobody watches. Then the workers look now and then between
/// two turns, and the monitor when they do not come to it.
///
/// How a new deadline cannot be missed: whoever adds one first adds it and then looks
/// until when the watcher sleeps; the watcher first says until when it will sleep and
/// then looks at the deadlines again.
#ifndef SLANG_RUNTIME_CORO_OUTSIDE_EVENTS_HPP
#define SLANG_RUNTIME_CORO_OUTSIDE_EVENTS_HPP

#include "sync_layer.hpp"
#include "timer_heap.hpp"
#include "wait_record.hpp"

#include <cstdint>
#include <limits>
#include <memory>

namespace slang::rt {

/// @brief Timers, and sleeping until one is due. See the head of this file.
class OutsideEvents {
public:
    /// @brief Nothing to wait for yet.
    /// @param heaps How many heaps share the timers; one for each core.
    explicit OutsideEvents(std::uint32_t heaps);

    /// @brief Adds a deadline. Any thread.
    /// @param node Node in no heap, with record and deadline.
    /// @param heap Any number; the same one from the same thread keeps threads apart.
    void add(TimerNode& node, std::size_t heap);
    /// @brief Takes a deadline out, if it is still in. Any thread.
    /// @param node Node given to add().
    void remove(TimerNode& node) { heaps_[node.heap].remove(node); }

    /// @brief Whether anything may happen that somebody waits for.
    /// @return False when a watcher would sleep forever.
    [[nodiscard]] bool is_anything_awaited() const noexcept { return earliest() != kNever; }

    /// @brief Ends the waits for what has happened. Does not sleep. Any thread.
    /// @return The waiters, for wake_all(), or null.
    [[nodiscard]] WaitNode* claim_due();

    /// @brief Sleeps until something has happened or call_watcher(). For the watcher.
    void sleep();
    /// @brief Ends the current or the next sleep(). Any thread.
    void call_watcher() { watcher_signal_.wake(); }

private:
    /// Earlier than any deadline, so that nobody calls a watcher that does not sleep.
    static constexpr std::int64_t kIsAwake = std::numeric_limits<std::int64_t>::min();

    [[nodiscard]] std::int64_t earliest() const noexcept;

    const std::uint32_t heap_count_;
    const std::unique_ptr<TimerHeap[]> heaps_;
    sync::Signal watcher_signal_;
    sync::Atomic<std::int64_t> watcher_sleeps_until_{kIsAwake};
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_OUTSIDE_EVENTS_HPP
