/// @file
/// @brief The queue of a channel, and sending and receiving on one.

#include "channel.hpp"

#include "slang/runtime/rt_panic.h"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <new>

namespace slang::rt {

using sync::LockScope;

namespace {
/// Values start here, behind the channel, aligned for every type.
constexpr std::size_t kSlotsOffset = (sizeof(Channel) + 15) / 16 * 16;
} // namespace

Channel& Channel::make(std::size_t capacity, std::size_t value_bytes,
                       ValueDestructor destroy_value)
{
    std::size_t slots_bytes = 0;
    void* block = nullptr;
    if (!__builtin_mul_overflow(capacity, value_bytes, &slots_bytes) &&
        slots_bytes < SIZE_MAX - kSlotsOffset)
        block = std::malloc(kSlotsOffset + slots_bytes);
    if (block == nullptr)
        slang_rt_panic("RT0003", "out of memory for a channel");
    return *new (block) Channel(capacity, value_bytes, destroy_value);
}

void Channel::drop_reference() noexcept
{
    if (references_.fetch_sub(1, std::memory_order_acq_rel) != 1)
        return;
    {
        const LockScope scope(lock_); // nobody else is left; it is for the checker
        if (destroy_value_ != nullptr) {
            for (; count_ > 0; --count_) {
                destroy_value_(slot(oldest_));
                oldest_ = oldest_ + 1 == capacity_ ? 0 : oldest_ + 1;
            }
        }
    }
    this->~Channel();
    std::free(this);
}

std::byte* Channel::slot(std::size_t index) noexcept
{
    return reinterpret_cast<std::byte*>(this) + kSlotsOffset + index * value_bytes_;
}

void Channel::copy_value(void* to, const void* from) const noexcept
{
    if (value_bytes_ != 0)
        std::memcpy(to, from, value_bytes_);
}

void Channel::push(const void* value)
{
    assert(count_ < capacity_);
    std::size_t place = oldest_ + count_;
    if (place >= capacity_)
        place -= capacity_;
    copy_value(slot(place), value);
    ++count_;
}

void Channel::pop_into(void* place)
{
    assert(count_ > 0);
    copy_value(place, slot(oldest_));
    oldest_ = oldest_ + 1 == capacity_ ? 0 : oldest_ + 1;
    --count_;
}

Channel::Attempt Channel::try_receive(WaitNode& node)
{
    if (count_ > 0) {
        pop_into(node.value);
        node.succeeded = true;
        WaitNode* const sender = senders_.claim_first();
        if (sender != nullptr) { // its value can move up now
            push(sender->value);
            sender->succeeded = true;
        }
        return {.is_done = true, .to_wake = sender};
    }
    if (WaitNode* const sender = senders_.claim_first()) {
        copy_value(node.value, sender->value);
        node.succeeded = true;
        sender->succeeded = true;
        return {.is_done = true, .to_wake = sender};
    }
    node.succeeded = false;
    return {.is_done = is_closed_};
}

Channel::Attempt Channel::try_send(WaitNode& node)
{
    node.succeeded = !is_closed_;
    if (is_closed_)
        return {.is_done = true};
    if (WaitNode* const receiver = receivers_.claim_first()) {
        copy_value(receiver->value, node.value);
        receiver->succeeded = true;
        return {.is_done = true, .to_wake = receiver};
    }
    if (count_ == capacity_) {
        node.succeeded = false;
        return {};
    }
    push(node.value);
    return {.is_done = true};
}

bool Channel::receive_now(void* place)
{
    WaitNode node;
    node.value = place;
    Attempt attempt;
    {
        const LockScope scope(lock_);
        attempt = try_receive(node);
    }
    if (attempt.to_wake != nullptr)
        attempt.to_wake->record->wake();
    return node.succeeded;
}

void Channel::close()
{
    WaitNode* receivers = nullptr;
    WaitNode* senders = nullptr;
    {
        const LockScope scope(lock_);
        is_closed_ = true;
        receivers = receivers_.claim_all(); // `succeeded` is still false
        senders = senders_.claim_all();
    }
    wake_all(receivers);
    wake_all(senders);
}

bool Channel::is_closed()
{
    const LockScope scope(lock_);
    return is_closed_;
}

void fail_send_on_closed_channel() { slang_rt_panic("RT0007", "send on closed channel"); }

bool ReceiveOperation::start(Channel* channel, void* value)
{
    if (was_cancelled_before())
        return false;
    channel_ = channel;
    node_.record = &record_;
    node_.value = value;
    Channel::Attempt attempt;
    {
        const LockScope scope(channel->lock());
        attempt = channel->try_receive(node_);
        if (!attempt.is_done)
            channel->link_receiver(node_);
    }
    if (attempt.to_wake != nullptr)
        attempt.to_wake->record->wake();
    return !attempt.is_done && stop_until_woken();
}

bool ReceiveOperation::finish(std::int32_t& has_value)
{
    if (was_cancelled() && channel_ != nullptr) {
        const LockScope scope(channel_->lock());
        channel_->unlink_receiver(node_);
    }
    has_value = node_.succeeded ? 1 : 0;
    return end();
}

bool SendOperation::start(Channel* channel, void* value)
{
    if (was_cancelled_before())
        return false;
    channel_ = channel;
    node_.record = &record_;
    node_.value = value;
    Channel::Attempt attempt;
    {
        const LockScope scope(channel->lock());
        attempt = channel->try_send(node_);
        if (!attempt.is_done)
            channel->link_sender(node_);
    }
    if (attempt.to_wake != nullptr)
        attempt.to_wake->record->wake();
    return !attempt.is_done && stop_until_woken();
}

bool SendOperation::finish(Nothing& /*out*/)
{
    if (was_cancelled()) {
        if (channel_ != nullptr) {
            const LockScope scope(channel_->lock());
            channel_->unlink_sender(node_);
        }
        return end();
    }
    if (!node_.succeeded)
        fail_send_on_closed_channel();
    return end();
}

} // namespace slang::rt
