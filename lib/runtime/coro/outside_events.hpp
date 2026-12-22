/// @file
/// @brief What makes tasks ready without another task doing it: the time, and
///        descriptors on which something arrives.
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

#include "descriptor.hpp"
#include "poller.hpp"
#include "sync_layer.hpp"
#include "timer_heap.hpp"
#include "wait_record.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <span>

namespace slang::rt {

/// @brief Timers and descriptors, and sleeping until there is something. See the head of this file.
class OutsideEvents {
public:
    /// @brief Nothing to wait for yet.
    /// @param heaps How many heaps share the timers; one for each core.
    explicit OutsideEvents(std::uint32_t heaps);

    /// @brief Adds a deadline. Any thread.
    /// @param node Node in no heap, with record and deadline.
    /// @param heap Any number; the same one from the same thread keeps threads apart.
    void add(WaitNode& node, std::size_t heap);
    /// @brief Takes a deadline out, if it is still in. Any thread.
    /// @param node Node given to add().
    void remove(WaitNode& node) { heaps_[node.timer_place.heap].remove(node); }

    /// @brief Whether anything may happen that somebody waits for.
    /// @return False when a watcher would sleep forever.
    [[nodiscard]] bool is_anything_awaited() const noexcept
    {
        return descriptors_.any() || earliest() != kNever;
    }

    /// @brief Starts to watch a descriptor. Any thread.
    /// @param fd Descriptor of the system, set to not block.
    /// @param error Set to the system's error number, or to 0.
    /// @return Null when the system cannot watch it.
    [[nodiscard]] Descriptor* open(int fd, int& error)
    {
        return descriptors_.open(poller_, fd, error);
    }
    /// @brief Stops watching. Any thread.
    /// @param descriptor What open() gave; nobody may use it any more.
    void close(Descriptor& descriptor) { descriptors_.close(poller_, descriptor); }

    /// @brief Whether an event may still wake somebody. Slower and exact, unlike
    ///        is_anything_awaited(), for which an open descriptor is enough.
    /// @return False when nobody waits for the time or a descriptor, and nobody who did is
    ///         about to be woken. Look for ready tasks after this, not before.
    [[nodiscard]] bool can_wake_somebody()
    {
        // Whoever claims waiters first counts, then takes them out, then wakes them.
        return earliest() != kNever || descriptors_.does_anybody_wait() ||
               claims_under_way_.load() > 0;
    }
    /// @brief Ends the waits for what has happened. Does not sleep. Any thread.
    /// @return The waiters, for wake(), which has to follow; or null.
    [[nodiscard]] WaitNode* claim_due();

    /// @brief Sleeps until something has happened or call_watcher(). For the watcher.
    /// @return As claim_due(); null when it was only called.
    [[nodiscard]] WaitNode* sleep();
    /// @brief Wakes those whose waits were ended.
    /// @param chain What claim_due() or sleep() gave, also if that is null.
    void wake(WaitNode* chain)
    {
        wake_all(chain);
        claims_under_way_.fetch_sub(1);
    }
    /// @brief Ends the current or the next sleep(). Any thread.
    void call_watcher() { poller_.wake(); }

private:
    /// Earlier than any deadline, so that nobody calls a watcher that does not sleep.
    static constexpr std::int64_t kIsAwake = std::numeric_limits<std::int64_t>::min();

    /// Most events taken at once; the rest comes with the next call.
    static constexpr std::size_t kMostEvents = 64;

    [[nodiscard]] std::int64_t earliest() const noexcept;
    [[nodiscard]] WaitNode* claim(std::span<const PollEvent> events);

    const std::uint32_t heap_count_;
    const std::unique_ptr<TimerHeap[]> heaps_;
    Poller poller_;
    WatchedDescriptors descriptors_;
    sync::Atomic<std::int64_t> watcher_sleeps_until_{kIsAwake};
    sync::Atomic<std::uint32_t> claims_under_way_{0};
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_OUTSIDE_EVENTS_HPP
