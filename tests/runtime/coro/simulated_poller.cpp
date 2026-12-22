/// @file
/// @brief A list of events instead of the system's.
///
/// It does what poller.hpp asks for and no more: look() of a busy worker may take events
/// from under the watcher, and an event can come for nothing.

#include "simulated_poller.hpp"

#include "sync_layer.hpp"
#include "timer_heap.hpp"

#include <vector>

namespace slang::rt {

namespace {

/// @brief What has happened and was not taken yet.
struct EventQueue {
    sync::Lock lock;
    std::vector<PollEvent> events SLANG_GUARDED_BY(lock);
    bool is_called SLANG_GUARDED_BY(lock) = false;
    sync::Signal signal;

    std::size_t take(std::span<PollEvent> room, bool& was_called) SLANG_EXCLUDES(lock)
    {
        const sync::LockScope scope(lock);
        was_called = is_called;
        std::size_t count = 0;
        for (; count < room.size() && !events.empty(); ++count) {
            room[count] = events.back();
            events.pop_back();
        }
        return count;
    }
};

EventQueue* g_queue = nullptr; // of the only scheduler; changed while nobody else runs

} // namespace

struct Poller::System : EventQueue {};

Poller::Poller() : system_(std::make_unique<System>()) { g_queue = system_.get(); }
Poller::~Poller() { g_queue = nullptr; }

int Poller::watch(int /*fd*/, Descriptor& /*descriptor*/) { return 0; }
void Poller::forget(int /*fd*/) {}

std::size_t Poller::sleep(std::int64_t deadline_ns, std::span<PollEvent> events)
{
    bool was_called = false;
    std::size_t count = system_->take(events, was_called);
    if (count == 0 && !was_called) {
        if (deadline_ns == kNever)
            system_->signal.sleep();
        else
            (void)system_->signal.sleep_until(deadline_ns);
        count = system_->take(events, was_called);
    }
    if (was_called) {
        const sync::LockScope scope(system_->lock);
        system_->is_called = false;
    }
    return count;
}

std::size_t Poller::look(std::span<PollEvent> events)
{
    bool is_for_the_watcher = false;
    return system_->take(events, is_for_the_watcher);
}

void Poller::wake()
{
    {
        const sync::LockScope scope(system_->lock);
        system_->is_called = true;
    }
    system_->signal.wake();
}

namespace test {

void descriptor_changes(Descriptor& descriptor, bool can_read, bool can_write)
{
    {
        const sync::LockScope scope(g_queue->lock);
        g_queue->events.push_back(
            {.descriptor = &descriptor, .can_read = can_read, .can_write = can_write});
    }
    g_queue->signal.wake();
}

} // namespace test
} // namespace slang::rt
