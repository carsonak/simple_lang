/// @file
/// @brief Sleeping until the next deadline.

#include "outside_events.hpp"

#include <algorithm>

namespace slang::rt {

OutsideEvents::OutsideEvents(std::uint32_t heaps)
    : heap_count_(heaps), heaps_(std::make_unique<TimerHeap[]>(heaps))
{
}

void OutsideEvents::add(TimerNode& node, std::size_t heap)
{
    // Afterwards the wait may end at any moment, and the node with it.
    const std::int64_t deadline = node.deadline_ns;
    node.heap = static_cast<std::uint32_t>(heap % heap_count_);
    heaps_[node.heap].add(node);
    if (deadline < watcher_sleeps_until_.load())
        call_watcher();
}

WaitNode* OutsideEvents::claim_due()
{
    WaitNode* due = nullptr;
    if (!is_anything_awaited())
        return due;
    WaitNode** end = &due;
    const std::int64_t now = sync::now_ns();
    for (std::uint32_t i = 0; i < heap_count_; ++i)
        if (heaps_[i].earliest() <= now)
            end = heaps_[i].claim_due(now, end);
    return due;
}

void OutsideEvents::sleep()
{
    std::int64_t deadline = earliest();
    for (;;) {
        watcher_sleeps_until_.store(deadline);
        const std::int64_t second_look = earliest();
        if (second_look >= deadline)
            break;
        deadline = second_look;
    }
    if (deadline == kNever)
        watcher_signal_.sleep();
    else
        (void)watcher_signal_.sleep_until(deadline);
    watcher_sleeps_until_.store(kIsAwake);
}

std::int64_t OutsideEvents::earliest() const noexcept
{
    std::int64_t result = kNever;
    for (std::uint32_t i = 0; i < heap_count_; ++i)
        result = std::min(result, heaps_[i].earliest());
    return result;
}

} // namespace slang::rt
