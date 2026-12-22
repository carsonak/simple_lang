/// @file
/// @brief Runs one scenario once, with simulated threads and simulated time.
///
/// Purpose: the primitives of simulated_sync.hpp call this class at each operation, and
/// it lets the strategy decide which thread goes on. Scenarios use explore.hpp instead.
///
/// Always holds:
///  - One simulated thread runs at a time, all of them on the same thread of the system.
///    It changes only inside point(), block() and when a thread ends.
///  - The points lie *after* the operations. An operation and the plain code before it
///    are one step; the plain code after it is another. So "hand over, then touch it
///    again" is found also when the touch is a plain read, which points before the
///    operations would hide.
///  - Time stands still while any thread can go on, then jumps to the next deadline.
///    All threads with that deadline can go on at once, in any order.
///  - The first finding ends the run. There are no exceptions to unwind the threads
///    with, so their stacks are dropped and what they own is not destroyed.
#ifndef SLANG_TESTS_SIMULATOR_SIMULATION_HPP
#define SLANG_TESTS_SIMULATOR_SIMULATION_HPP

#include "fiber.hpp"
#include "finding.hpp"
#include "strategy.hpp"

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace slang::rt::sim {

/// A wait without a deadline.
inline constexpr std::int64_t kNoDeadline = std::numeric_limits<std::int64_t>::max();

/// @brief What a thread can wait for.
enum class WaitKind : std::uint8_t { Nothing, Lock, Signal, Thread, Time };

/// @brief What a thread waits for.
struct WaitReason {
    WaitKind kind = WaitKind::Nothing; ///< Selects the member that counts.
    /// The signal, or the word of the lock: the holder's index plus one.
    const void* object = nullptr;
    ThreadIndex thread = 0; ///< The thread to be joined.

    /// @brief Compares all members.
    /// @return Whether both wait for the same.
    bool operator==(const WaitReason&) const = default;
};

/// @brief The simulated threads of one run, and their time.
class Simulation {
public:
    /// @brief What a simulated thread runs.
    using Entry = void (*)(void* argument);

    /// @brief How a run ended.
    struct Result {
        std::optional<Finding> finding; ///< The bug, if there was one.
        std::uint32_t steps = 0;        ///< Operations that all threads did.
    };

    /// @brief Prepares runs. The stacks are reused from one to the next.
    /// @param max_steps A run with more steps is reported as one that does not end.
    explicit Simulation(std::uint32_t max_steps);
    ~Simulation();
    Simulation(const Simulation&) = delete;
    Simulation& operator=(const Simulation&) = delete;

    /// @brief The simulation that the caller runs in.
    /// @return Null outside of run(), where the primitives do their work and nothing else.
    static Simulation* current() noexcept { return active_; }

    /// @name For explore.cpp
    /// @{

    /// @brief Runs @p body as thread 0 until it returns or something is found.
    /// @param strategy Takes the decisions.
    /// @param body The scenario. Outlives the call.
    /// @return How it ended.
    Result run(Strategy& strategy, const std::function<void()>& body);
    /// @brief After a finding, prints the stack of each thread to standard error.
    ///        Does nothing without AddressSanitizer, which knows how to.
    void print_stacks();
    /// @}

    /// @name For the primitives, called by simulated threads
    /// @{

    /// @brief The calling thread.
    /// @return Its number.
    [[nodiscard]] ThreadIndex current_thread() const { return current_; }
    /// @brief Ends an operation: another thread may go on here.
    void point();
    /// @brief Counts an operation after which a change of thread makes no difference.
    void count_step();
    /// @brief Waits until a wake_waiters() with the same reason, or the deadline. The
    ///        caller has to look again whether its condition holds.
    /// @param reason What the thread waits for.
    /// @param deadline_ns Time by now_ns().
    void block(const WaitReason& reason, std::int64_t deadline_ns = kNoDeadline);
    /// @brief Lets every thread go on that waits for @p reason.
    /// @param reason As given to block().
    void wake_waiters(const WaitReason& reason);
    /// @brief Takes back wake_waiters() for threads that have not gone on yet: another
    ///        was faster. Trying them would only add orderings that change nothing.
    /// @param reason As given to block().
    void hold_back_waiters(const WaitReason& reason);
    /// @brief Whether a thread waits for something.
    /// @param reason As given to block().
    /// @return True also for one that was woken but has not gone on yet.
    [[nodiscard]] bool has_waiters(const WaitReason& reason) const;

    /// @brief Starts a thread. It runs at the earliest at the next point.
    /// @param entry Function to run.
    /// @param argument Passed to @p entry.
    /// @return Its number.
    ThreadIndex start_thread(Entry entry, void* argument);
    /// @brief Waits for the end of a thread.
    /// @param thread Its number.
    void join_thread(ThreadIndex thread);

    /// @brief The simulated time.
    /// @return Nanoseconds since some moment before the run.
    [[nodiscard]] std::int64_t now_ns() const { return now_ns_; }
    /// @brief The calling thread's pointer in a ThreadSlot.
    /// @param slot Address that tells slots apart.
    /// @return The pointer, null at first. Valid until the next point.
    void*& slot_value(const void* slot);

    /// @brief Takes a decision for the code under test.
    /// @param alternatives How many there are.
    /// @return A number below @p alternatives, or 0.
    std::uint32_t choose(std::uint32_t alternatives);
    /// @brief Decides whether a weak compare-exchange fails without a reason.
    /// @return Whether it fails.
    bool fail_weakly() { return strategy_->fail_weakly(); }

    /// @brief Ends the run with a finding.
    /// @param kind What sort of bug.
    /// @param message What happened. The calling thread's number is put before it.
    [[noreturn]] void fail(FindingKind kind, const std::string& message);
    /// @}

private:
    enum class ThreadState : std::uint8_t { Ready, Waiting, Ended };

    struct SimulatedThread {
        std::unique_ptr<Fiber> fiber;
        Entry entry = nullptr;
        void* argument = nullptr;
        ThreadState state = ThreadState::Ready;
        /// Kept until the thread goes on, for hold_back_waiters().
        WaitReason waits_for;
        std::int64_t deadline_ns = kNoDeadline;
        bool has_begun = false;
        bool is_joined = false;
        std::vector<std::pair<const void*, void*>> slots;
    };

    static void run_threads_forever();
    static void run_body(void* simulation);

    void end_current_thread();
    void check_all_joined();
    void go_on_with_any(bool current_can_go_on);
    void collect_candidates(bool with_current);
    void advance_time();
    void switch_to(ThreadIndex next);
    void print_stack_if_asked();
    [[noreturn]] void end_run_with(Finding finding);
    [[nodiscard]] std::string describe_threads() const;
    [[nodiscard]] std::string describe_wait(const SimulatedThread& thread) const;

    static Simulation* active_;

    const std::uint32_t max_steps_;
    Strategy* strategy_ = nullptr;
    const std::function<void()>* body_ = nullptr;
    /// The stack that run() was called on.
    Fiber host_;
    std::vector<std::unique_ptr<Fiber>> idle_fibers_;
    std::vector<SimulatedThread> threads_;
    std::vector<ThreadIndex> candidates_;
    ThreadIndex current_ = 0;
    std::int64_t now_ns_ = 0;
    std::uint32_t steps_ = 0;
    std::uint32_t steps_without_switch_ = 0;
    std::optional<Finding> finding_;
    bool prints_stacks_ = false;
};

} // namespace slang::rt::sim

#endif // SLANG_TESTS_SIMULATOR_SIMULATION_HPP
