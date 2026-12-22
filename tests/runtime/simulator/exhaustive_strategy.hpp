/// @file
/// @brief Every ordering with at most so many preemptions, one after the other.
///
/// A preemption takes the turn from a thread that could have gone on. Most concurrency
/// bugs need one or two, and bounding them keeps the number of orderings polynomial in
/// the length of the run (Musuvathi and Qadeer, "Iterative Context Bounding", 2007).
/// Who goes on after a thread has to wait is always tried in full, and costs nothing.
/// Only a thread that ran for very long without waiting is followed by the next in turn,
/// without a decision, or a loop that waits for another thread would have no end.
///
/// The search repeats the run with the last decision changed that has an alternative
/// left. This only works when a scenario does the same thing for the same decisions;
/// when it does not, has_diverged() says so.
#ifndef SLANG_TESTS_SIMULATOR_EXHAUSTIVE_STRATEGY_HPP
#define SLANG_TESTS_SIMULATOR_EXHAUSTIVE_STRATEGY_HPP

#include "strategy.hpp"

#include <memory>
#include <string_view>
#include <vector>

namespace slang::rt::sim {

/// @brief Depth-first search over all decisions.
class ExhaustiveStrategy final : public Strategy {
public:
    /// @brief Prepares the first run, in which no thread is preempted.
    /// @param max_preemptions Most preemptions in one run. A weak compare-exchange that
    ///                        fails without a reason counts as one, or loops around it
    ///                        would never end.
    explicit ExhaustiveStrategy(std::uint32_t max_preemptions);

    /// @brief Reads what replay_text() wrote.
    /// @param text The text.
    /// @return A strategy whose next run is that run, or null if the text is another's.
    static std::unique_ptr<ExhaustiveStrategy> from_replay(std::string_view text);

    /// @brief Moves on to the next ordering after a run has ended.
    /// @return False when there are no more.
    bool begin_next_run();

    /// @brief Whether the scenario behaved differently after the same decisions.
    /// @return True from the first difference on.
    [[nodiscard]] bool has_diverged() const { return diverged_; }

    ThreadIndex pick_thread(const ThreadChoice& choice) override;
    void let_others_go_on(ThreadIndex thread) override;
    std::uint32_t choose(std::uint32_t alternatives) override;
    bool fail_weakly() override;
    [[nodiscard]] std::string replay_text() const override;

private:
    struct Decision {
        std::uint32_t chosen;
        /// 0 when read from a text, which does not say.
        std::uint32_t alternatives;
    };

    std::uint32_t decide(std::uint32_t alternatives);

    std::uint32_t max_preemptions_;
    std::uint32_t preemptions_ = 0;
    /// The decisions of this run, then those that it has still to repeat.
    std::vector<Decision> decisions_;
    std::size_t decided_ = 0;
    bool diverged_ = false;
};

} // namespace slang::rt::sim

#endif // SLANG_TESTS_SIMULATOR_EXHAUSTIVE_STRATEGY_HPP
