/// @file
/// @brief Moving entries up and down the heap.

#include "timer_heap.hpp"

#include <algorithm>
#include <cassert>

namespace slang::rt {

using sync::LockScope;

TimerHeap::~TimerHeap() { assert(entries_.empty() && "somebody still waits for this"); }

void TimerHeap::add(WaitNode& node)
{
    const LockScope scope(lock_);
    assert(!node.is_linked);
    node.is_linked = true;
    const Entry entry{.deadline_ns = node.deadline_ns, .node = &node};
    entries_.push_back(entry);
    move_up(entry, entries_.size() - 1);
    publish_earliest();
}

void TimerHeap::remove(WaitNode& node)
{
    const LockScope scope(lock_);
    if (!node.is_linked)
        return;
    take_out(node.timer_place.position);
    publish_earliest();
}

WaitNode** TimerHeap::claim_due(std::int64_t now_ns, WaitNode** chain)
{
    const LockScope scope(lock_);
    while (!entries_.empty() && entries_.front().deadline_ns <= now_ns) {
        WaitNode& node = *entries_.front().node;
        take_out(0);
        if (!node.record->try_claim(node.index))
            continue; // it ended otherwise, and finds its timer gone
        node.next = nullptr;
        *chain = &node;
        chain = &node.next;
    }
    publish_earliest();
    return chain;
}

void TimerHeap::place(Entry entry, std::size_t position)
{
    entries_[position] = entry;
    entry.node->timer_place.position = static_cast<std::uint32_t>(position);
}

void TimerHeap::move_up(Entry entry, std::size_t position)
{
    while (position > 0) {
        const std::size_t parent = (position - 1) / kChildren;
        if (entries_[parent].deadline_ns <= entry.deadline_ns)
            break;
        place(entries_[parent], position);
        position = parent;
    }
    place(entry, position);
}

void TimerHeap::move_down(Entry entry, std::size_t position)
{
    for (;;) {
        const std::size_t first = position * kChildren + 1;
        if (first >= entries_.size())
            break;
        const std::size_t end = std::min(first + kChildren, entries_.size());
        std::size_t earliest = first;
        for (std::size_t child = first + 1; child < end; ++child)
            if (entries_[child].deadline_ns < entries_[earliest].deadline_ns)
                earliest = child;
        if (entry.deadline_ns <= entries_[earliest].deadline_ns)
            break;
        place(entries_[earliest], position);
        position = earliest;
    }
    place(entry, position);
}

void TimerHeap::take_out(std::size_t position)
{
    entries_[position].node->is_linked = false;
    const Entry last = entries_.back();
    entries_.pop_back();
    if (position == entries_.size())
        return;
    // The last one fills the gap. It may belong above it as well as below.
    if (position > 0 &&
        last.deadline_ns < entries_[(position - 1) / kChildren].deadline_ns)
        move_up(last, position);
    else
        move_down(last, position);
}

void TimerHeap::publish_earliest()
{
    const std::int64_t earliest =
        entries_.empty() ? kNever : entries_.front().deadline_ns;
    if (earliest_.load(std::memory_order_relaxed) != earliest)
        earliest_.store(earliest);
}

} // namespace slang::rt
