/// @file
/// @brief How a run's decisions are taken: the interface between simulation.cpp, which
///        asks, and the two strategies, which answer.
///
/// Always holds: the answers depend only on the strategy's own state and the questions
/// so far. That is what makes a run repeatable.
#ifndef SLANG_TESTS_SIMULATOR_STRATEGY_HPP
#define SLANG_TESTS_SIMULATOR_STRATEGY_HPP

#include <cstdint>
#include <span>
#include <string>

namespace slang::rt::sim {

/// @brief Number of a simulated thread in its run. The scenario's body is 0, the
///        others count up in the order in which they were started.
using ThreadIndex = std::uint32_t;

/// @brief The threads that could go on now.
struct ThreadChoice {
    /// At least two. The current thread comes first when it can go on; the others
    /// follow in turn, beginning with the one after it.
    std::span<const ThreadIndex> candidates;
    /// False when the current thread waits or has ended.
    bool current_can_go_on = false;
};

/// @brief Takes the decisions of one run after the other.
class Strategy {
public:
    Strategy() = default;
    Strategy(const Strategy&) = delete;
    Strategy& operator=(const Strategy&) = delete;
    virtual ~Strategy() = default;

    /// @brief Decides which thread goes on.
    /// @param choice The threads to choose from.
    /// @return One of the candidates.
    virtual ThreadIndex pick_thread(const ThreadChoice& choice) = 0;

    /// @brief Learns that a thread ran for long without waiting, perhaps in a loop that
    ///        waits for another thread. The next one in turn goes on without a decision.
    /// @param thread The thread that has to let others go on.
    virtual void let_others_go_on(ThreadIndex thread) = 0;

    /// @brief Takes a decision for the code under test.
    /// @param alternatives How many there are, at least two.
    /// @return A number below @p alternatives.
    virtual std::uint32_t choose(std::uint32_t alternatives) = 0;

    /// @brief Decides whether a weak compare-exchange fails without a reason.
    /// @return Whether it fails.
    virtual bool fail_weakly() = 0;

    /// @brief Describes the current run so that it can be repeated.
    /// @return Text that the strategy's `from_replay` accepts.
    [[nodiscard]] virtual std::string replay_text() const = 0;
};

} // namespace slang::rt::sim

#endif // SLANG_TESTS_SIMULATOR_STRATEGY_HPP
