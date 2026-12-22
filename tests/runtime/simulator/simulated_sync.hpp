/// @file
/// @brief The primitives of sync_layer.hpp for the simulator. Include that file instead.
///
/// Same names and signatures as real_sync.hpp. Every operation below is a point at which
/// another simulated thread may go on; outside of a simulated run the operations only do
/// their work. simulation.hpp says where exactly the points lie.
///
/// Limits:
///  - **Only sequentially consistent memory is modelled.** Memory orders are accepted and
///    ignored, so a wrong `relaxed` is not found here. That is left to ThreadSanitizer
///    and to review.
///  - Races on plain variables are not looked for; ThreadSanitizer does that too.
///  - Time stands still while any thread can go on. A loop that only watches the clock
///    never ends and is reported; let time pass with sim::let_time_pass().
///  - `Atomic` has no `wait` and `notify`: the runtime sleeps on a Signal only, and code
///    that tries does not compile here.
///  - Thread::start() ignores the size of the stack and never fails.
#ifndef SLANG_TESTS_SIMULATOR_SIMULATED_SYNC_HPP
#define SLANG_TESTS_SIMULATOR_SIMULATED_SYNC_HPP

#include "simulated_atomic.hpp" // IWYU pragma: export
#include "simulation.hpp"
#include "thread_safety.hpp"

#include <cstddef>
#include <cstdint>

namespace slang::rt::sync {

/// @brief Mutual exclusion. As large as the real one, so that layouts are the same.
///
/// Whoever waits can get it next, in any order. Releasing it without holding it, taking
/// it twice, and destroying it while it is held or waited for are findings.
class SLANG_CAPABILITY("lock") Lock {
public:
    Lock() = default;
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    ~Lock();

    /// @brief Takes the lock, waiting for whoever holds it.
    void acquire() noexcept SLANG_ACQUIRE();
    /// @brief Takes the lock if nobody holds it.
    /// @return Whether it is held now.
    [[nodiscard]] bool try_acquire() noexcept SLANG_TRY_ACQUIRE(true);
    /// @brief Gives the lock back.
    void release() noexcept SLANG_RELEASE();

private:
    [[nodiscard]] sim::WaitReason wait_reason() const
    {
        return {.kind = sim::WaitKind::Lock, .object = &holder_};
    }

    /// The holder's number plus one, 0 when free.
    std::uint32_t holder_ = 0;
};

/// @brief Lets one thread sleep until another wakes it.
class Signal {
public:
    Signal() = default;
    Signal(const Signal&) = delete;
    Signal& operator=(const Signal&) = delete;
    ~Signal();

    /// @brief Sleeps until wake(), or returns at once when it came before.
    void sleep();
    /// @brief Sleeps until wake() or @p deadline_ns, whichever is first.
    /// @param deadline_ns Time by now_ns().
    /// @return Whether wake() ended the sleep.
    bool sleep_until(std::int64_t deadline_ns);
    /// @brief Ends the current or the next sleep. Several wakes count as one.
    void wake();

private:
    [[nodiscard]] sim::WaitReason wait_reason() const
    {
        return {.kind = sim::WaitKind::Signal, .object = this};
    }

    bool is_set_ = false;
};

/// @brief A simulated thread. Join it before the scenario ends.
class Thread {
public:
    /// @brief What a thread runs.
    using Entry = void (*)(void* argument);

    /// @brief Starts @p entry on a new thread. Only within a scenario.
    /// @param entry Function to run.
    /// @param argument Passed to @p entry.
    /// @param stack_bytes Ignored.
    /// @return Always true.
    [[nodiscard]] bool start(Entry entry, void* argument, std::size_t stack_bytes);
    /// @brief Waits until the function has returned.
    void join();

private:
    sim::ThreadIndex index_ = 0;
};

/// @brief One pointer for each simulated thread, null at first.
/// @tparam T What it points to.
/// @tparam Tag Tells slots of the same type apart.
template <class T, class Tag>
class ThreadSlot {
public:
    /// @brief The calling thread's pointer.
    /// @return What this thread stored last, or null.
    static T* get() noexcept { return static_cast<T*>(value()); }
    /// @brief Changes the calling thread's pointer.
    /// @param pointer New value; the slot does not own it.
    static void set(T* pointer) noexcept { value() = pointer; }

private:
    static void*& value() noexcept
    {
        // Its address stands for the slot; its value is used outside of runs
        static void* outside_of_runs = nullptr;
        sim::Simulation* const run = sim::Simulation::current();
        return run == nullptr ? outside_of_runs : run->slot_value(&outside_of_runs);
    }
};

/// @brief Tells running threads apart.
/// @return An address that no other running thread gets.
const void* this_thread() noexcept;

/// @brief A point at which another thread may go on.
void give_way() noexcept;

/// @brief The simulated time.
/// @return Nanoseconds; never less than before. 0 outside of a scenario.
std::int64_t now_ns() noexcept;

} // namespace slang::rt::sync

#endif // SLANG_TESTS_SIMULATOR_SIMULATED_SYNC_HPP
