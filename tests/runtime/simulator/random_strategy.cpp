/// @file
/// @brief Random orderings with priorities and a few change points.

#include "random_strategy.hpp"

#include "replay_text.hpp"

namespace slang::rt::sim {

namespace {

constexpr std::string_view kReplayPrefix = "random:";
/// Priorities given at the start lie above, those of dropped threads below.
constexpr std::uint64_t kStartPriorities = std::uint64_t{1} << 63U;
/// Length to expect of the first run, before anything was measured.
constexpr std::uint64_t kFirstExpectedPicks = 32;
/// One in so many weak compare-exchanges fails without a reason.
constexpr std::uint64_t kWeakFailureRate = 16;

} // namespace

RandomStrategy::RandomStrategy(std::uint32_t max_change_points)
    : max_change_points_(max_change_points)
{
}

std::unique_ptr<RandomStrategy>
RandomStrategy::from_replay(std::string_view text, std::uint32_t max_change_points)
{
    std::uint64_t seed = 0;
    std::uint64_t expected_picks = 0;
    if (!skip_word(text, kReplayPrefix) || !read_number(text, seed) ||
        !skip_word(text, ":") || !read_number(text, expected_picks) || !text.empty() ||
        expected_picks == 0)
        return nullptr;
    auto strategy = std::make_unique<RandomStrategy>(max_change_points);
    strategy->longest_run_ = expected_picks;
    strategy->begin_run(seed);
    return strategy;
}

std::string RandomStrategy::replay_text() const
{
    return std::string(kReplayPrefix) + std::to_string(seed_) + ":" +
           std::to_string(expected_picks_);
}

void RandomStrategy::begin_run(std::uint64_t seed)
{
    longest_run_ = std::max(longest_run_, picks_);
    expected_picks_ = longest_run_ == 0 ? kFirstExpectedPicks : longest_run_;
    picks_ = 0;
    seed_ = seed;
    random_state_ = seed;
    lowest_priority_ = kStartPriorities;
    priorities_.clear();
    change_points_.clear();
    const std::uint64_t change_points = next_random() % (max_change_points_ + 1ULL);
    for (std::uint64_t i = 0; i < change_points; ++i)
        change_points_.push_back(next_random() % expected_picks_);
}

/// SplitMix64: good enough here, and neighbouring seeds give unrelated numbers.
std::uint64_t RandomStrategy::next_random()
{
    random_state_ += 0x9E3779B97F4A7C15ULL;
    std::uint64_t mixed = random_state_;
    mixed = (mixed ^ (mixed >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    mixed = (mixed ^ (mixed >> 27U)) * 0x94D049BB133111EBULL;
    return mixed ^ (mixed >> 31U);
}

std::uint64_t& RandomStrategy::priority_of(ThreadIndex thread)
{
    while (priorities_.size() <= thread)
        priorities_.push_back(next_random() | kStartPriorities);
    return priorities_[thread];
}

void RandomStrategy::drop_below_all(ThreadIndex thread)
{
    priority_of(thread) = --lowest_priority_;
}

ThreadIndex RandomStrategy::pick_thread(const ThreadChoice& choice)
{
    if (choice.current_can_go_on && std::ranges::contains(change_points_, picks_)) {
        const ThreadIndex current = choice.candidates.front();
        if (next_random() % 2 == 0)
            drop_below_all(current);
        else
            priority_of(current) = next_random() | kStartPriorities;
    }
    ++picks_;
    ThreadIndex best = choice.candidates.front();
    for (const ThreadIndex candidate : choice.candidates)
        if (priority_of(candidate) > priority_of(best))
            best = candidate;
    return best;
}

void RandomStrategy::let_others_go_on(ThreadIndex thread) { drop_below_all(thread); }

std::uint32_t RandomStrategy::choose(std::uint32_t alternatives)
{
    return static_cast<std::uint32_t>(next_random() % alternatives);
}

bool RandomStrategy::fail_weakly() { return next_random() % kWeakFailureRate == 0; }

} // namespace slang::rt::sim
