/// @file
/// @brief Waiting for descriptors: no change may be missed, whoever takes the event.

#include "simulated_poller.hpp"
#include "wait_source_check.hpp"

#include "descriptor.hpp"
#include "scheduler.hpp"
#include "sleep.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace slang::rt::test {
namespace {

/// @brief A pipe as the system has it: it tells only when it stops being empty.
class SimulatedPipe {
public:
    SimulatedPipe()
    {
        int error = 0;
        descriptor_ = Scheduler::current()->events().open(0, error);
    }
    ~SimulatedPipe() { Scheduler::current()->events().close(*descriptor_); }
    SimulatedPipe(const SimulatedPipe&) = delete;
    SimulatedPipe& operator=(const SimulatedPipe&) = delete;

    /// @brief Puts bytes in, from any thread.
    /// @param count How many.
    void write(int count)
    {
        bool was_empty = false;
        {
            const sync::LockScope scope(lock_);
            was_empty = bytes_ == 0;
            bytes_ += count;
        }
        if (was_empty)
            descriptor_changes(*descriptor_, true, false);
    }
    /// @brief Takes one byte if there is one.
    /// @return Whether there was.
    bool try_read()
    {
        const sync::LockScope scope(lock_);
        if (bytes_ == 0)
            return false;
        --bytes_;
        return true;
    }
    [[nodiscard]] Descriptor& descriptor() const { return *descriptor_; }

private:
    sync::Lock lock_;
    int bytes_ SLANG_GUARDED_BY(lock_) = 0;
    Descriptor* descriptor_ = nullptr;
};

/// @brief What std does to read, one byte at a time.
/// @param pipe Where from.
/// @param count How many bytes.
/// @param read Counts them; stays behind when cancelled.
TestCoroutine read_bytes(SimulatedPipe& pipe, int count, int& read)
{
    while (count > 0) {
        const std::uint32_t seen = pipe.descriptor().changes(Side::Read);
        if (pipe.try_read()) {
            --count;
            ++read;
            continue;
        }
        if (!co_await run_operation<ReadinessOperation>(static_cast<Nothing*>(nullptr),
                                                        &pipe.descriptor(), Side::Read, seen))
            co_return;
    }
}

TestCoroutine write_bytes(SimulatedPipe& pipe, int count)
{
    pipe.write(count);
    co_return;
}

TestCoroutine one_reader()
{
    SimulatedPipe pipe;
    int read = 0;
    Task* const reader = spawn(read_bytes(pipe, 3, read));
    pipe.write(1);
    pipe.write(2);
    SIM_CHECK(co_await join(reader));
    SIM_CHECK(read == 3);
}

TEST_CASE("A reader gets everything that is written", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U})
        sim::explore("descriptor: " + std::to_string(workers) + " workers",
                     scheduler_search(),
                     [&] { run_program(simulated_workers(workers), one_reader); });
}

/// One change is all that the system tells, and both have to notice it.
TestCoroutine two_readers()
{
    SimulatedPipe pipe;
    int read[2] = {};
    Task* const first = spawn(read_bytes(pipe, 1, read[0]));
    Task* const second = spawn(read_bytes(pipe, 1, read[1]));
    pipe.write(2);
    SIM_CHECK(co_await join(first));
    SIM_CHECK(co_await join(second));
    SIM_CHECK(read[0] + read[1] == 2);
}

TEST_CASE("Two readers of one descriptor both go on", "[coro][sim]")
{
    sim::explore("descriptor: two readers", scheduler_search(),
                 [] { run_program(simulated_workers(2), two_readers); });
}

TestCoroutine cancelled_reader()
{
    SimulatedPipe pipe;
    int read = 0;
    Task* const reader = spawn(read_bytes(pipe, 1, read));
    Task* const writer = spawn(write_bytes(pipe, 1));
    (void)co_await cancel_and_drop(reader);
    SIM_CHECK(co_await join(writer));
    int rest = 0;
    co_await read_bytes(pipe, 1 - read, rest);
    SIM_CHECK(read + rest == 1); // the byte is neither lost nor read twice
}

TEST_CASE("Cancelling a reader loses nothing", "[coro][sim]")
{
    sim::explore("descriptor: cancelled", scheduler_search(),
                 [] { run_program(simulated_workers(2), cancelled_reader); });
}

/// Writes when the time has come, from a thread that is no worker.
struct Outside {
    SimulatedPipe* pipe;
    static void write_later(void* self)
    {
        sim::let_time_pass(1000);
        static_cast<Outside*>(self)->pipe->write(1);
    }
};

/// Whoever sleeps in the poller has to notice deadlines, bytes and new work.
TestCoroutine everything_at_once()
{
    SimulatedPipe pipe;
    Outside outside{&pipe};
    sync::Thread thread;
    (void)thread.start(&Outside::write_later, &outside, 0);
    int read = 0;
    Task* const reader = spawn(read_bytes(pipe, 1, read));
    SIM_CHECK(co_await run_operation<SleepOperation>(static_cast<Nothing*>(nullptr),
                                                     std::int64_t{1000}));
    SIM_CHECK(co_await join(reader));
    SIM_CHECK(read == 1);
    thread.join();
}

TEST_CASE("The watcher notices time and descriptors", "[coro][sim]")
{
    for (const std::uint32_t workers : {1U, 2U})
        sim::explore("descriptor: and time, " + std::to_string(workers) + " workers",
                     scheduler_search(),
                     [&] { run_program(simulated_workers(workers), everything_at_once); });
}

TestCoroutine computing_beside_a_reader()
{
    SimulatedPipe pipe;
    int read = 0;
    Task* const reader = spawn(read_bytes(pipe, 1, read));
    co_await yield_turn();
    pipe.write(1);
    for (int turns = 0; !reader->is_done(); ++turns) {
        SIM_CHECK(turns < 100);
        co_await yield_turn();
    }
    SIM_CHECK(co_await join(reader));
}

TEST_CASE("A busy worker looks at descriptors too", "[coro][sim]")
{
    sim::explore("descriptor: beside a busy worker", scheduler_search(),
                 [] { run_program(simulated_workers(1), computing_beside_a_reader); });
}

} // namespace
} // namespace slang::rt::test
