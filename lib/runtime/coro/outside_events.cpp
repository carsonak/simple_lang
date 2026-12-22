/// @file
/// @brief Sleeping until the next deadline or event, and waking whom they concern.

#include "outside_events.hpp"

#include <algorithm>
#include <array>

namespace slang::rt {

OutsideEvents::OutsideEvents(std::uint32_t heaps)
    : heap_count_(heaps), heaps_(std::make_unique<TimerHeap[]>(heaps))
{
}

void OutsideEvents::add(WaitNode& node, std::size_t heap)
{
    // Afterwards the wait may end at any moment, and the node with it.
    const std::int64_t deadline = node.deadline_ns;
    node.timer_place.heap = static_cast<std::uint32_t>(heap % heap_count_);
    heaps_[node.timer_place.heap].add(node);
    if (deadline < watcher_sleeps_until_.load())
        call_watcher();
}

WaitNode* OutsideEvents::claim_due()
{
    std::array<PollEvent, kMostEvents> events;
    const std::size_t count = descriptors_.any() ? poller_.look(events) : 0;
    return claim(std::span(events).first(count));
}

WaitNode* OutsideEvents::sleep()
{
    std::int64_t deadline = earliest();
    for (;;) {
        watcher_sleeps_until_.store(deadline);
        const std::int64_t second_look = earliest();
        if (second_look >= deadline)
            break;
        deadline = second_look;
    }
    std::array<PollEvent, kMostEvents> events;
    const std::size_t count = poller_.sleep(deadline, events);
    watcher_sleeps_until_.store(kIsAwake);
    return claim(std::span(events).first(count));
}

WaitNode* OutsideEvents::claim(std::span<const PollEvent> events)
{
    claims_under_way_.fetch_add(1); // before anybody is taken out
    WaitNode* chain = nullptr;
    WaitNode** end = &chain;
    for (const PollEvent& event : events) {
        if (event.can_read)
            end = event.descriptor->claim_waiters(Side::Read, end);
        if (event.can_write)
            end = event.descriptor->claim_waiters(Side::Write, end);
    }
    if (earliest() == kNever)
        return chain; // spares the clock
    const std::int64_t now = sync::now_ns();
    for (std::uint32_t i = 0; i < heap_count_; ++i)
        if (heaps_[i].earliest() <= now)
            end = heaps_[i].claim_due(now, end);
    return chain;
}

std::int64_t OutsideEvents::earliest() const noexcept
{
    std::int64_t result = kNever;
    for (std::uint32_t i = 0; i < heap_count_; ++i)
        result = std::min(result, heaps_[i].earliest());
    return result;
}

} // namespace slang::rt
