/// @file
/// @brief The simulator finds planted bugs with both strategies, and nothing in the
///        same code without the bug.

#include "explore.hpp"
#include "sync_layer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace {

namespace sim = slang::rt::sim;
namespace sync = slang::rt::sync;
using sim::FindingKind;

sim::Options only_exhaustive()
{
    sim::Options options;
    options.random_runs = 0;
    return options;
}

sim::Options only_random()
{
    sim::Options options;
    options.max_exhaustive_runs = 0;
    return options;
}

/// @brief Checks that each strategy finds the bug in one scenario, and that both pass
///        its twin.
/// @param name Name of the scenario.
/// @param kind What has to be found.
/// @param scenario Called with whether the bug is in.
void check_twins(const std::string& name, FindingKind kind, void (*scenario)(bool has_bug))
{
    for (const sim::Options& options : {only_exhaustive(), only_random()}) {
        const sim::Report report = sim::search(name, options, [&] { scenario(true); });
        REQUIRE(report.finding);
        CHECK(report.finding->kind == kind);
        CHECK_FALSE(report.replay.empty());
    }
    const sim::Report fixed =
        sim::explore(name + ", fixed", {}, [&] { scenario(false); });
    CHECK(fixed.is_complete);
}

/// The sleeper looks for work, finds none, announces itself and sleeps. Work that comes
/// between the look and the announcement wakes nobody.
void lost_wakeup(bool has_bug)
{
    sync::Atomic<int> work{0};
    sync::Atomic<bool> sleeps{false};
    sync::Signal signal;
    sim::run_together(
        [&] {
            while (work.load() == 0) {
                sleeps.store(true);
                if (!has_bug && work.load() != 0)
                    break;
                signal.sleep();
            }
        },
        [&] {
            work.store(1);
            if (sleeps.exchange(false))
                signal.wake();
        });
    SIM_CHECK(work.load() == 1);
}

void lost_update(bool has_bug)
{
    sync::Atomic<int> count{0};
    const auto increment = [&] {
        if (has_bug)
            count.store(count.load() + 1);
        else
            count.fetch_add(1);
    };
    sim::run_together(increment, increment);
    SIM_CHECK(count.load() == 2);
}

void locks_in_opposite_order(bool has_bug)
{
    sync::Lock first;
    sync::Lock second;
    const auto take_both = [](sync::Lock& outer, sync::Lock& inner) {
        const sync::LockScope outer_scope(outer);
        const sync::LockScope inner_scope(inner);
    };
    sim::run_together([&] { take_both(first, second); },
                      [&] {
                          if (has_bug)
                              take_both(second, first);
                          else
                              take_both(first, second);
                      });
}

/// A thread puts a timer into the list on which another one sleeps, which had looked
/// before and does not know the new deadline.
void missed_timeout(bool has_bug)
{
    constexpr std::int64_t kNever = 0;
    sync::Atomic<std::int64_t> timer{kNever};
    sync::Signal timers_changed;
    const std::int64_t deadline = sync::now_ns() + 500;
    sim::run_together(
        [&] {
            while (true) {
                const std::int64_t next = timer.load();
                if (next == kNever)
                    timers_changed.sleep();
                else if (!timers_changed.sleep_until(next))
                    break;
            }
            SIM_CHECK(sync::now_ns() == deadline);
        },
        [&] {
            timer.store(deadline);
            if (!has_bug)
                timers_changed.wake();
        });
}

} // namespace

TEST_CASE("simulator finds a lost wakeup", "[simulator]")
{
    check_twins("lost wakeup", FindingKind::Deadlock, &lost_wakeup);
}

TEST_CASE("simulator finds a lost update", "[simulator]")
{
    check_twins("lost update", FindingKind::CheckFailed, &lost_update);
}

TEST_CASE("simulator finds locks taken in opposite orders", "[simulator]")
{
    check_twins("opposite lock order", FindingKind::Deadlock, &locks_in_opposite_order);
}

TEST_CASE("simulator finds a missed timeout", "[simulator]")
{
    check_twins("missed timeout", FindingKind::Deadlock, &missed_timeout);
}

TEST_CASE("simulator says what each thread waits for", "[simulator]")
{
    const sim::Report report = sim::search("deadlock message", only_exhaustive(),
                                           [] { locks_in_opposite_order(true); });
    REQUIRE(report.finding);
    const std::string& message = report.finding->message;
    CAPTURE(message);
    CHECK(message.contains("thread 0 waits for the end of thread 1"));
    CHECK(message.contains("thread 1 waits for the lock 0x"));
    CHECK(message.contains("which thread 2 holds"));
    CHECK(message.contains("thread 2 waits for the lock 0x"));
    CHECK(message.contains("which thread 1 holds"));
}
