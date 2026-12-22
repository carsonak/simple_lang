/// @file
/// @brief The simulated primitives behave like the real ones, and misuse is found.

#include "explore.hpp"
#include "sync_layer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <set>

namespace {

namespace sim = slang::rt::sim;
namespace sync = slang::rt::sync;
using sim::FindingKind;

/// @brief Checks that a scenario has a bug of a certain kind.
/// @param name Name of the scenario.
/// @param kind What has to be found.
/// @param body The scenario.
void check_found(const char* name, FindingKind kind, const std::function<void()>& body)
{
    sim::Options options;
    options.max_steps = 2'000;
    const sim::Report report = sim::search(name, options, body);
    REQUIRE(report.finding);
    CAPTURE(report.finding->message);
    CHECK(report.finding->kind == kind);
}

enum class Color : std::uint8_t { Red, Green };

} // namespace

static_assert(sizeof(sync::Lock) == 4, "layouts must not differ from the real runtime");
static_assert(sizeof(sync::Atomic<std::uint8_t>) == 1);

TEST_CASE("simulated atomics compute like std::atomic", "[simulator]")
{
    sync::Atomic<std::uint8_t> number{250};
    CHECK(number.fetch_add(10) == 250);
    CHECK(number.load(std::memory_order_acquire) == 4);
    CHECK(number.fetch_sub(5) == 4);
    CHECK(number == 255);
    CHECK(++number == 0);
    CHECK(number-- == 0);
    CHECK(number.fetch_and(0) == 255);
    CHECK(number.fetch_or(6) == 0);
    CHECK(number.fetch_and(3) == 6);
    CHECK(number.fetch_xor(3) == 2);
    CHECK((number += 4) == 5);

    int values[3] = {};
    sync::Atomic<int*> pointer{values};
    CHECK(pointer.fetch_add(2) == values);
    CHECK(--pointer == values + 1);

    sync::Atomic<Color> color{Color::Red};
    Color expected = Color::Green;
    CHECK_FALSE(color.compare_exchange_strong(expected, Color::Green));
    CHECK(expected == Color::Red);
    CHECK(color.compare_exchange_strong(expected, Color::Green, std::memory_order_acq_rel,
                                        std::memory_order_acquire));
    CHECK(color.exchange(Color::Red) == Color::Green);

    sync::Atomic<bool> flag;
    flag.store(true, std::memory_order_release);
    CHECK(flag);
}

TEST_CASE("a weak compare-exchange sometimes fails without a reason", "[simulator]")
{
    check_found("weak compare-exchange", FindingKind::CheckFailed, [] {
        sync::Atomic<int> value{0};
        int expected = 0;
        SIM_CHECK(value.compare_exchange_weak(expected, 1));
    });
    sim::explore("weak compare-exchange in a loop", {}, [] {
        sync::Atomic<int> value{0};
        const auto add = [&] {
            int seen = value.load();
            while (!value.compare_exchange_weak(seen, seen + 1)) {}
        };
        sim::run_together(add, add);
        SIM_CHECK(value.load() == 2);
    });
}

TEST_CASE("the exhaustive search sees every outcome", "[simulator]")
{
    std::set<std::uint32_t> outcomes;
    sim::Options options;
    options.random_runs = 0;
    const sim::Report report = sim::explore("all outcomes", options, [&] {
        sync::Atomic<std::uint32_t> digits{0};
        const auto append = [&](std::uint32_t digit) {
            digits.store(digits.load() * 4 + digit);
        };
        sim::run_together([&] { append(1); }, [&] { append(2); });
        outcomes.insert(digits.load() * 3 + sim::choose(3));
    });
    CHECK(report.is_complete);
    // One after the other (6 or 9), or one of the two lost (1 or 2), times three choices
    CHECK(outcomes == std::set<std::uint32_t>{3, 4, 5, 6, 7, 8, 18, 19, 20, 27, 28, 29});
}

TEST_CASE("a search that reaches its limit says so", "[simulator]")
{
    sim::Options options;
    options.max_exhaustive_runs = 10;
    options.random_runs = 0;
    const sim::Report report = sim::explore("limited", options, [] {
        sync::Atomic<int> value{0};
        const auto write = [&] {
            for (int i = 0; i < 5; ++i)
                value.store(i);
        };
        sim::run_together(write, write);
    });
    CHECK(report.exhaustive.runs == 10);
    CHECK_FALSE(report.is_complete);
}

TEST_CASE("simulated time jumps to the next deadline", "[simulator]")
{
    sim::explore("time", {}, [] {
        const std::int64_t begin = sync::now_ns();
        sync::Signal signal;
        SIM_CHECK(!signal.sleep_until(begin + 1'000'000'000));
        SIM_CHECK(sync::now_ns() == begin + 1'000'000'000);
        signal.wake();
        signal.wake();
        SIM_CHECK(signal.sleep_until(begin)); // The wake counts, also after the deadline
        SIM_CHECK(!signal.sleep_until(begin));
        SIM_CHECK(sync::now_ns() == begin + 1'000'000'000);
    });
}

TEST_CASE("a wake can meet the deadline", "[simulator]")
{
    std::set<bool> outcomes;
    sim::explore("wake at the deadline", {}, [&] {
        sync::Signal signal;
        bool woken = false;
        sim::run_together([&] { woken = signal.sleep_until(sync::now_ns() + 100); },
                          [&] {
                              sim::let_time_pass(100);
                              signal.wake();
                          });
        outcomes.insert(woken);
    });
    CHECK(outcomes == std::set<bool>{false, true});
}

TEST_CASE("a loop that waits for another thread ends", "[simulator]")
{
    sim::Options options;
    options.max_exhaustive_runs = 1'000; // The loops make each run long
    sim::explore("spinning", options, [] {
        sync::Atomic<bool> ready{false};
        const auto spin = [&] {
            while (!ready.load()) {}
        };
        sim::run_together(spin, spin, [&] { ready.store(true); });
    });
}

TEST_CASE("each simulated thread has its own slot", "[simulator]")
{
    struct FirstTag;
    struct SecondTag;
    using First = sync::ThreadSlot<int, FirstTag>;
    using Second = sync::ThreadSlot<int, SecondTag>;
    sim::explore("thread slots", {}, [] {
        sync::Atomic<int> pause{0};
        const auto use_slot = [&] {
            int mine = 0;
            SIM_CHECK(First::get() == nullptr);
            First::set(&mine);
            pause.store(1);
            SIM_CHECK(First::get() == &mine);
            SIM_CHECK(Second::get() == nullptr);
        };
        sim::run_together(use_slot, use_slot);
        SIM_CHECK(First::get() == nullptr);
    });
    CHECK(First::get() == nullptr);
}

TEST_CASE("misuse of the primitives is found", "[simulator]")
{
    // The compiler would find these three as well
    check_found("release without the lock", FindingKind::LockMisuse, [] {
        sync::Lock lock;
        sim::run_together([&]() SLANG_UNCHECKED_LOCKING { lock.acquire(); },
                          [&]() SLANG_UNCHECKED_LOCKING { lock.release(); });
    });
    check_found("lock taken twice", FindingKind::LockMisuse, []() SLANG_UNCHECKED_LOCKING {
        sync::Lock lock;
        lock.acquire();
        lock.acquire();
    });
    check_found("lock destroyed while held", FindingKind::LockMisuse,
                []() SLANG_UNCHECKED_LOCKING {
                    sync::Lock lock;
                    SIM_CHECK(lock.try_acquire());
                });
    check_found("two sleepers", FindingKind::SignalMisuse, [] {
        sync::Signal signal;
        const auto sleep = [&] { signal.sleep(); };
        sim::run_together(sleep, sleep);
    });
    check_found("thread never joined", FindingKind::ThreadMisuse, [] {
        sync::Thread thread;
        SIM_CHECK(thread.start([](void*) {}, nullptr, 0));
    });
    check_found("endless loop", FindingKind::StepLimit, [] {
        const sync::Atomic<bool> never{false};
        while (!never.load()) {}
    });
    check_found("endless look at the clock", FindingKind::StepLimit, [] {
        const std::int64_t end = sync::now_ns() + 1;
        while (sync::now_ns() < end) {}
    });
    int outlives_the_run = 0;
    check_found("scenario with a memory", FindingKind::NotDeterministic, [&] {
        sync::Atomic<int> value{0};
        const auto write = [&] {
            for (int i = 0; i < outlives_the_run; ++i)
                value.store(i);
        };
        ++outlives_the_run;
        sim::run_together(write, write);
    });
}
