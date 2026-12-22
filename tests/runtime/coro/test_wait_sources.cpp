/// @file
/// @brief Everything that a coroutine can wait for, see wait_source_check.hpp. Add each
///        new operation here.

#include "wait_source_check.hpp"

#include "channel.hpp"
#include "mutex.hpp"
#include "select.hpp"
#include "semaphore.hpp"
#include "wait_group.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <tuple>

namespace slang::rt::test {
namespace {

/// A channel that lives as long as its owner.
class OwnedChannel {
public:
    explicit OwnedChannel(std::size_t capacity)
        : channel_(&Channel::make(capacity, sizeof(int), nullptr))
    {
    }
    OwnedChannel(const OwnedChannel&) = delete;
    OwnedChannel& operator=(const OwnedChannel&) = delete;
    ~OwnedChannel() { channel_->drop_reference(); }

    Channel* get() const { return channel_; }

    /// @return Whether a value was there without waiting.
    bool try_receive(int& value)
    {
        WaitNode node;
        node.value = &value;
        return attempt(node, &Channel::try_receive) && node.succeeded;
    }
    /// @return Whether there was room without waiting.
    bool try_send(int value)
    {
        WaitNode node;
        node.value = &value;
        return attempt(node, &Channel::try_send) && node.succeeded;
    }

private:
    bool attempt(WaitNode& node, Channel::Attempt (Channel::*what)(WaitNode&))
        SLANG_UNCHECKED_LOCKING
    {
        Channel::Attempt result;
        {
            const sync::LockScope scope(channel_->lock());
            result = (channel_->*what)(node);
        }
        if (result.to_wake != nullptr)
            result.to_wake->record->wake();
        return result.is_done;
    }

    Channel* channel_;
};

struct ReceiveSource {
    using Operation = ReceiveOperation;
    using Result = std::int32_t;
    static constexpr bool kTakesIt = true;
    OwnedChannel channel{1};
    int received = 0;

    auto arguments() { return std::tuple(channel.get(), static_cast<void*>(&received)); }
    void make_ready() { SIM_CHECK(channel.try_send(7)); }
    bool is_ready()
    {
        int value = 0;
        const bool was_there = channel.try_receive(value);
        SIM_CHECK(was_there ? value == 7 : received == 7);
        return was_there;
    }
};

struct SendSource {
    using Operation = SendOperation;
    using Result = Nothing;
    static constexpr bool kTakesIt = true; // the free place
    OwnedChannel channel{1};
    int sent = 2;

    SendSource() { SIM_CHECK(channel.try_send(1)); }
    auto arguments() { return std::tuple(channel.get(), static_cast<void*>(&sent)); }
    void make_ready()
    {
        int value = 0;
        SIM_CHECK(channel.try_receive(value));
        SIM_CHECK(value == 1);
    }
    bool is_ready() { return channel.try_send(3); }
};

/// The second of two channels gets a value.
struct SelectSource {
    using Operation = SelectOperation;
    using Result = std::int32_t;
    static constexpr bool kTakesIt = true;
    // In one object, so that the order of their locks is the same in every run.
    struct Channels {
        OwnedChannel quiet{1};
        OwnedChannel used{1};
    } channels;
    int values[2] = {};
    SelectArm arms[2];

    auto arguments()
    {
        for (int i = 0; i < 2; ++i) {
            arms[i].node.value = &values[i];
            arms[i].channel = (i == 0 ? channels.quiet : channels.used).get();
        }
        return std::tuple(&arms[0], std::uint32_t{2}, std::int32_t{0});
    }
    void make_ready() { SIM_CHECK(channels.used.try_send(7)); }
    bool is_ready()
    {
        int value = 0;
        SIM_CHECK(channels.quiet.try_send(1)); // no arm is left behind to take it
        SIM_CHECK(channels.quiet.try_receive(value));
        return channels.used.try_receive(value);
    }
};

struct MutexSource {
    using Operation = LockOperation;
    using Result = Nothing;
    static constexpr bool kTakesIt = true;
    Mutex mutex;

    MutexSource() { SIM_CHECK(mutex.try_acquire()); }
    auto arguments() { return std::tuple(&mutex); }
    void make_ready() { mutex.release(); }
    bool is_ready() { return mutex.try_acquire(); }
};

struct SemaphoreSource {
    using Operation = AcquireOperation;
    using Result = Nothing;
    static constexpr bool kTakesIt = true;
    Semaphore semaphore{0};

    auto arguments() { return std::tuple(&semaphore); }
    void make_ready() { semaphore.release(); }
    bool is_ready() { return semaphore.try_acquire(); }
};

struct WaitGroupSource {
    using Operation = WaitGroupOperation;
    using Result = Nothing;
    static constexpr bool kTakesIt = false; // all waiters go on
    WaitGroup group;

    WaitGroupSource() { group.add(1); }
    auto arguments() { return std::tuple(&group); }
    void make_ready() { group.add(-1); }
    bool is_ready()
    {
        WaitNode node;
        const bool is_zero = group.is_zero_or_link(node);
        if (!is_zero)
            group.unlink(node);
        return is_zero;
    }
};

TEST_CASE("Receiving is a correct wait", "[coro][sim]")
{
    check_wait_source<ReceiveSource>("receive");
}
TEST_CASE("Sending is a correct wait", "[coro][sim]")
{
    check_wait_source<SendSource>("send");
}
TEST_CASE("Selecting is a correct wait", "[coro][sim]")
{
    check_wait_source<SelectSource>("select");
}
TEST_CASE("Locking a mutex is a correct wait", "[coro][sim]")
{
    check_wait_source<MutexSource>("mutex");
}
TEST_CASE("Taking a permit is a correct wait", "[coro][sim]")
{
    check_wait_source<SemaphoreSource>("semaphore");
}
TEST_CASE("Waiting for a group is a correct wait", "[coro][sim]")
{
    check_wait_source<WaitGroupSource>("wait group");
}

/// Both waiters have to go on after one event.
/// @tparam Source As for check_wait_source(), without is_ready().
template <class Source>
TestCoroutine two_waiters()
{
    Source source;
    bool has_it[2] = {};
    Task* const first = spawn(wait_for(source, has_it[0]));
    Task* const second = spawn(wait_for(source, has_it[1]));
    source.make_ready();
    SIM_CHECK(co_await join(first));
    SIM_CHECK(co_await join(second));
    SIM_CHECK(has_it[0] && has_it[1]);
}

struct ClosedSource {
    using Operation = ReceiveOperation;
    using Result = std::int32_t;
    OwnedChannel channel{0};
    int received = 0;

    auto arguments() { return std::tuple(channel.get(), static_cast<void*>(&received)); }
    void make_ready() { channel.get()->close(); }
};

TEST_CASE("An event for all wakes every waiter", "[coro][sim]")
{
    sim::explore("wait group: two waiters", scheduler_search(), [] {
        run_program(simulated_workers(2), [] { return two_waiters<WaitGroupSource>(); });
    });
    sim::explore("channel: two receivers and the end", scheduler_search(), [] {
        run_program(simulated_workers(2), [] { return two_waiters<ClosedSource>(); });
    });
}

} // namespace
} // namespace slang::rt::test
