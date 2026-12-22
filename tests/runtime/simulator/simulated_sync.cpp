/// @file
/// @brief The simulated lock, signal, thread and clock.

#include "simulated_sync.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>

namespace slang::rt::sync {

namespace {

using sim::FindingKind;
using sim::Simulation;

/// Holder of a lock that was taken outside of a run.
constexpr std::uint32_t kHeldOutside = ~std::uint32_t{0};

std::uint32_t caller_as_holder(const Simulation* run)
{
    return run == nullptr ? kHeldOutside : run->current_thread() + 1;
}

/// The caller's simulation, for operations that cannot do without one.
Simulation& simulation_for(const char* operation)
{
    Simulation* const run = Simulation::current();
    if (run == nullptr) {
        std::fprintf(stderr, "simulator: %s outside of a scenario\n", operation);
        std::abort();
    }
    return *run;
}

} // namespace

Lock::~Lock()
{
    Simulation* const run = Simulation::current();
    if (run != nullptr && (holder_ != 0 || run->has_waiters(wait_reason())))
        run->fail(FindingKind::LockMisuse, "destroys a lock that is held or waited for");
}

void Lock::acquire() noexcept
{
    Simulation* const run = Simulation::current();
    if (run != nullptr) {
        if (holder_ == caller_as_holder(run))
            run->fail(FindingKind::LockMisuse, "takes a lock that it holds already");
        while (holder_ != 0)
            run->block(wait_reason());
        run->hold_back_waiters(wait_reason());
    }
    holder_ = caller_as_holder(run);
    if (run != nullptr)
        run->point();
}

bool Lock::try_acquire() noexcept
{
    Simulation* const run = Simulation::current();
    const bool is_taken = holder_ == 0;
    if (is_taken) {
        holder_ = caller_as_holder(run);
        if (run != nullptr)
            run->hold_back_waiters(wait_reason());
    }
    if (run != nullptr)
        run->point();
    return is_taken;
}

void Lock::release() noexcept
{
    Simulation* const run = Simulation::current();
    if (run != nullptr && holder_ != caller_as_holder(run))
        run->fail(FindingKind::LockMisuse, "releases a lock that it does not hold");
    holder_ = 0;
    if (run != nullptr) {
        run->wake_waiters(wait_reason());
        run->point(); // Another thread may free the lock here
    }
}

Signal::~Signal()
{
    Simulation* const run = Simulation::current();
    if (run != nullptr && run->has_waiters(wait_reason()))
        run->fail(FindingKind::SignalMisuse, "destroys a signal on which a thread sleeps");
}

void Signal::sleep() { (void)sleep_until(sim::kNoDeadline); }

bool Signal::sleep_until(std::int64_t deadline_ns)
{
    Simulation& run = simulation_for("Signal::sleep");
    if (run.has_waiters(wait_reason()))
        run.fail(FindingKind::SignalMisuse, "sleeps on a signal where another thread does");
    if (!is_set_ && deadline_ns > run.now_ns())
        run.block(wait_reason(), deadline_ns);
    const bool woken = is_set_;
    is_set_ = false;
    run.point();
    return woken;
}

void Signal::wake()
{
    is_set_ = true;
    if (Simulation* const run = Simulation::current()) {
        run->wake_waiters(wait_reason());
        run->point(); // The sleeper may free the signal here
    }
}

bool Thread::start(Entry entry, void* argument, std::size_t /*stack_bytes*/)
{
    Simulation& run = simulation_for("Thread::start");
    index_ = run.start_thread(entry, argument);
    run.point();
    return true;
}

void Thread::join() { simulation_for("Thread::join").join_thread(index_); }

const void* this_thread() noexcept
{
    static const std::array<char, 256> addresses{};
    const Simulation* const run = Simulation::current();
    // More threads than that are in no scenario; .at() says so if one comes.
    return run == nullptr ? addresses.data() : &addresses.at(run->current_thread());
}

void give_way() noexcept
{
    if (Simulation* const run = Simulation::current())
        run->point();
}

std::int64_t now_ns() noexcept
{
    Simulation* const run = Simulation::current();
    if (run == nullptr)
        return 0;
    // Not a point: the clock reads the same whoever ran before, and what others do
    // between here and the next operation they could have done before this one.
    run->count_step();
    return run->now_ns();
}

} // namespace slang::rt::sync
