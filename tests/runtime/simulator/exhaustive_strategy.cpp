/// @file
/// @brief Depth-first search over all decisions with a bound on preemptions.

#include "exhaustive_strategy.hpp"

#include "replay_text.hpp"

namespace slang::rt::sim {

namespace {

constexpr std::string_view kReplayPrefix = "choices:";
/// A run has far fewer decisions; a larger number in a text is a typing error.
constexpr std::size_t kMostDecisions = std::size_t{1} << 24U;

} // namespace

ExhaustiveStrategy::ExhaustiveStrategy(std::uint32_t max_preemptions)
    : max_preemptions_(max_preemptions)
{
}

// Nearly all decisions are 0, so the text names only the others: "choices:2:57=1,83=2"
// is a run with at most two preemptions whose decisions 57 and 83 differ.
std::string ExhaustiveStrategy::replay_text() const
{
    std::string text = std::string(kReplayPrefix) + std::to_string(max_preemptions_) + ":";
    bool is_first = true;
    for (std::size_t i = 0; i < decisions_.size(); ++i) {
        if (decisions_[i].chosen == 0)
            continue;
        if (!is_first)
            text += ',';
        is_first = false;
        text += std::to_string(i) + "=" + std::to_string(decisions_[i].chosen);
    }
    return text;
}

std::unique_ptr<ExhaustiveStrategy> ExhaustiveStrategy::from_replay(std::string_view text)
{
    std::uint32_t max_preemptions = 0;
    if (!skip_word(text, kReplayPrefix) || !read_number(text, max_preemptions) ||
        !skip_word(text, ":"))
        return nullptr;
    auto strategy = std::make_unique<ExhaustiveStrategy>(max_preemptions);
    while (!text.empty()) {
        std::size_t position = 0;
        std::uint32_t chosen = 0;
        if (!read_number(text, position) || !skip_word(text, "=") ||
            !read_number(text, chosen) || position < strategy->decisions_.size() ||
            position > kMostDecisions || (!skip_word(text, ",") && !text.empty()))
            return nullptr;
        strategy->decisions_.resize(position, Decision{.chosen = 0, .alternatives = 0});
        strategy->decisions_.push_back({.chosen = chosen, .alternatives = 0});
    }
    return strategy;
}

bool ExhaustiveStrategy::begin_next_run()
{
    // Fewer decisions than were to be repeated: the scenario took another way
    if (decided_ < decisions_.size())
        diverged_ = true;
    while (!decisions_.empty() &&
           decisions_.back().chosen + 1 >= decisions_.back().alternatives)
        decisions_.pop_back();
    decided_ = 0;
    preemptions_ = 0;
    if (decisions_.empty())
        return false;
    ++decisions_.back().chosen;
    return true;
}

std::uint32_t ExhaustiveStrategy::decide(std::uint32_t alternatives)
{
    if (decided_ == decisions_.size())
        decisions_.push_back({.chosen = 0, .alternatives = alternatives});
    Decision& decision = decisions_[decided_++];
    if (decision.alternatives == 0)
        decision.alternatives = alternatives;
    if (decision.alternatives != alternatives || decision.chosen >= alternatives) {
        diverged_ = true;
        return 0;
    }
    return decision.chosen;
}

ThreadIndex ExhaustiveStrategy::pick_thread(const ThreadChoice& choice)
{
    if (choice.current_can_go_on && preemptions_ == max_preemptions_)
        return choice.candidates.front();
    const std::uint32_t chosen =
        decide(static_cast<std::uint32_t>(choice.candidates.size()));
    if (choice.current_can_go_on && chosen != 0)
        ++preemptions_;
    return choice.candidates[chosen];
}

// Nothing to remember: no decision was taken, and no preemption used up
void ExhaustiveStrategy::let_others_go_on(ThreadIndex /*thread*/) {}

std::uint32_t ExhaustiveStrategy::choose(std::uint32_t alternatives)
{
    return decide(alternatives);
}

bool ExhaustiveStrategy::fail_weakly()
{
    if (preemptions_ == max_preemptions_ || decide(2) == 0)
        return false;
    ++preemptions_;
    return true;
}

} // namespace slang::rt::sim
