/// @file
/// @brief Random orderings with priorities and a few change points, from a seed.
///
/// Each thread gets a random priority and the highest one that can go on always does,
/// except that at a few random moments the running thread loses its priority. A bug that
/// needs `d` such moments is then found with a probability that does not shrink with the
/// number of possible orderings (Burckhardt and others, "A Randomized Scheduler with
/// Probabilistic Guarantees of Finding Bugs", 2010).
///
/// There the thread always drops below all others. Here it gets a new random priority
/// every other time, or two threads could never take turns while a third one that could
/// go on stands still.
///
/// Rejected: a random thread at each point. Threads then advance at about the same
/// speed, and bugs that need one to stand still for long are hardly ever seen.
#ifndef SLANG_TESTS_SIMULATOR_RANDOM_STRATEGY_HPP
#define SLANG_TESTS_SIMULATOR_RANDOM_STRATEGY_HPP

#include "strategy.hpp"

#include <algorithm>
#include <memory>
#include <string_view>
#include <vector>

namespace slang::rt::sim {

/// @brief Orderings from a seed.
class RandomStrategy final : public Strategy {
public:
    /// @brief Prepares the first run.
    /// @param max_change_points Most moments per run at which priorities change.
    explicit RandomStrategy(std::uint32_t max_change_points);

    /// @brief Reads what replay_text() wrote.
    /// @param text The text.
    /// @param max_change_points The same as in the run that is repeated.
    /// @return A strategy whose next run is that run, or null if the text is another's.
    static std::unique_ptr<RandomStrategy> from_replay(std::string_view text,
                                                       std::uint32_t max_change_points);

    /// @brief Starts the next run.
    /// @param seed Decides everything, together with the longest run so far, over whose
    ///             length the change points are spread.
    void begin_run(std::uint64_t seed);

    ThreadIndex pick_thread(const ThreadChoice& choice) override;
    void let_others_go_on(ThreadIndex thread) override;
    std::uint32_t choose(std::uint32_t alternatives) override;
    bool fail_weakly() override;
    [[nodiscard]] std::string replay_text() const override;

private:
    std::uint64_t next_random();
    std::uint64_t& priority_of(ThreadIndex thread);
    void drop_below_all(ThreadIndex thread);

    std::uint32_t max_change_points_;
    std::uint64_t seed_ = 0;
    std::uint64_t random_state_ = 0;
    /// Number of picks over which this run's change points are spread.
    std::uint64_t expected_picks_ = 0;
    /// Most picks in one of the runs before.
    std::uint64_t longest_run_ = 0;
    std::uint64_t picks_ = 0;
    std::vector<std::uint64_t> change_points_;
    std::vector<std::uint64_t> priorities_;
    std::uint64_t lowest_priority_ = 0;
};

} // namespace slang::rt::sim

#endif // SLANG_TESTS_SIMULATOR_RANDOM_STRATEGY_HPP
