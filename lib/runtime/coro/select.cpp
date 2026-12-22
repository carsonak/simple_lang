/// @file
/// @brief Locking several channels, trying the arms, and waiting for the first.

#include "select.hpp"

#include "worker.hpp"

#include "slang/runtime/coroutine_layout.h"

#include <cstddef>
#include <functional>

namespace slang::rt {

using sync::LockScope;

static_assert(offsetof(SelectArm, node) + offsetof(WaitNode, value) ==
              SLANG_SELECT_ARM_VALUE);
static_assert(offsetof(SelectArm, node) + offsetof(WaitNode, succeeded) ==
              SLANG_SELECT_ARM_SUCCEEDED);
static_assert(offsetof(SelectArm, channel) == SLANG_SELECT_ARM_CHANNEL);
static_assert(offsetof(SelectArm, is_send) == SLANG_SELECT_ARM_IS_SEND);
static_assert(sizeof(SelectArm) == SLANG_SELECT_ARM_BYTES);

namespace {

/// @brief Fills in SelectArm::lock_order by insertion: a `select` has few arms.
void sort_by_channel(SelectArm* arms, std::uint32_t count)
{
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t place = i;
        while (place > 0 && std::less<>{}(arms[i].channel,
                                          arms[arms[place - 1].lock_order].channel)) {
            arms[place].lock_order = arms[place - 1].lock_order;
            --place;
        }
        arms[place].lock_order = i;
    }
}

/// @brief A number that differs from call to call, so that no arm is preferred.
std::uint64_t any_number()
{
    if (Worker* const worker = Worker::current())
        return worker->random();
    static sync::Atomic<std::uint64_t> next{0};
    return next.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

// The checker cannot follow a number of locks that is known at run time only.
void SelectOperation::lock_all() SLANG_UNCHECKED_LOCKING
{
    const Channel* before = nullptr;
    for (std::uint32_t i = 0; i < count_; ++i) {
        Channel* const channel = arms_[arms_[i].lock_order].channel;
        if (channel != before)
            channel->lock().acquire();
        before = channel;
    }
}

void SelectOperation::unlock_all() SLANG_UNCHECKED_LOCKING
{
    const Channel* before = nullptr;
    for (std::uint32_t i = 0; i < count_; ++i) {
        Channel* const channel = arms_[arms_[i].lock_order].channel;
        if (channel != before)
            channel->lock().release();
        before = channel;
    }
}

Channel::Attempt SelectOperation::try_arms() SLANG_UNCHECKED_LOCKING
{
    const std::uint64_t first = count_ > 1 ? any_number() : 0;
    for (std::uint32_t i = 0; i < count_; ++i) {
        const auto number = static_cast<std::uint32_t>((first + i) % count_);
        SelectArm& arm = arms_[number];
        const Channel::Attempt attempt = arm.is_send != 0
                                             ? arm.channel->try_send(arm.node)
                                             : arm.channel->try_receive(arm.node);
        if (attempt.is_done) {
            chosen_ = static_cast<std::int32_t>(number);
            return attempt;
        }
    }
    return {};
}

bool SelectOperation::start(SelectArm* arms, std::uint32_t count,
                            std::int32_t has_default) SLANG_UNCHECKED_LOCKING
{
    if (was_cancelled_before())
        return false;
    arms_ = arms;
    count_ = count;
    for (std::uint32_t i = 0; i < count; ++i) {
        WaitNode node;
        node.record = &record_;
        node.value = arms[i].node.value; // the caller has set only this
        node.index = i;
        arms[i].node = node;
    }
    sort_by_channel(arms, count);
    lock_all();
    const Channel::Attempt attempt = try_arms();
    if (attempt.is_done || has_default != 0) {
        unlock_all();
        if (attempt.to_wake != nullptr)
            attempt.to_wake->record->wake();
        return false;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        if (arms[i].is_send != 0)
            arms[i].channel->link_sender(arms[i].node);
        else
            arms[i].channel->link_receiver(arms[i].node);
    }
    has_stopped_ = true;
    unlock_all();
    return stop_until_woken();
}

bool SelectOperation::finish(std::int32_t& chosen)
{
    if (has_stopped_) {
        for (std::uint32_t i = 0; i < count_; ++i) {
            SelectArm& arm = arms_[i];
            const LockScope scope(arm.channel->lock());
            if (arm.is_send != 0)
                arm.channel->unlink_sender(arm.node);
            else
                arm.channel->unlink_receiver(arm.node);
        }
        if (!was_cancelled())
            chosen_ = static_cast<std::int32_t>(record_.winner());
    }
    chosen = chosen_;
    if (!was_cancelled() && chosen_ >= 0) {
        const SelectArm& arm = arms_[chosen_];
        if (arm.is_send != 0 && !arm.node.succeeded)
            fail_send_on_closed_channel();
    }
    return end();
}

} // namespace slang::rt
