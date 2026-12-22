/// @file
/// @brief Adding, taking and stealing ready tasks.

#include "ready_queue.hpp"

#include <algorithm>
#include <cassert>
#include <utility>

namespace slang::rt {

using sync::LockScope;

void ReadyQueue::append(Task& task)
{
    task.next_in_queue = nullptr;
    (newest_ != nullptr ? newest_->next_in_queue : oldest_) = &task;
    newest_ = &task;
}

Task* ReadyQueue::pop_oldest()
{
    Task* const task = oldest_;
    if (task == nullptr)
        return nullptr;
    oldest_ = std::exchange(task->next_in_queue, nullptr);
    if (oldest_ == nullptr)
        newest_ = nullptr;
    return task;
}

void ReadyQueue::add_last(Task& task)
{
    const LockScope scope(lock_);
    append(task);
    count_.fetch_add(1);
}

void ReadyQueue::add_next(Task& task)
{
    const LockScope scope(lock_);
    if (Task* const displaced = std::exchange(next_, &task))
        append(*displaced);
    count_.fetch_add(1);
}

Task* ReadyQueue::take()
{
    if (!has_tasks())
        return nullptr;
    const LockScope scope(lock_);
    const bool pass_the_others =
        next_ != nullptr && (oldest_ == nullptr || next_in_a_row_ < kMostNextInARow);
    next_in_a_row_ = pass_the_others ? next_in_a_row_ + 1 : 0;
    Task* const task = pass_the_others ? std::exchange(next_, nullptr) : pop_oldest();
    if (task != nullptr)
        count_.fetch_sub(1);
    return task;
}

Task* ReadyQueue::steal_half_into(ReadyQueue& destination)
{
    assert(this != &destination);
    if (!has_tasks())
        return nullptr;
    // Never both locks at once: two thieves could each hold what the other needs.
    Task* first = nullptr;
    Task* rest = nullptr;
    Task* last = nullptr;
    std::size_t moved = 0;
    {
        const LockScope scope(lock_);
        const std::size_t count = count_.load(std::memory_order_relaxed);
        const std::size_t wanted = std::min((count + 1) / 2, kMostStolen);
        first = pop_oldest();
        if (first == nullptr)
            first = std::exchange(next_, nullptr);
        while (first != nullptr && moved + 1 < wanted) {
            Task* const task = pop_oldest();
            if (task == nullptr)
                break;
            (last != nullptr ? last->next_in_queue : rest) = task;
            last = task;
            ++moved;
        }
        if (first != nullptr)
            count_.fetch_sub(moved + 1);
    }
    if (rest != nullptr) {
        const LockScope scope(destination.lock_);
        (destination.newest_ != nullptr ? destination.newest_->next_in_queue
                                        : destination.oldest_) = rest;
        destination.newest_ = last;
        destination.count_.fetch_add(moved);
    }
    return first;
}

} // namespace slang::rt
