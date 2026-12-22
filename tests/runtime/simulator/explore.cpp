/// @file
/// @brief Searching with both strategies, repeating one run, and reporting.

#include "explore.hpp"

#include "crash_note.hpp"
#include "exhaustive_strategy.hpp"
#include "random_strategy.hpp"
#include "simulation.hpp"
#include "slang/support/compiler.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdio>
#include <tuple>
#include <utility>

#if SLANG_HAS_ASAN
#include <sanitizer/lsan_interface.h>
#endif

namespace slang::rt::sim {

namespace {

constexpr const char* kReplayVariable = "SLANG_SIM_REPLAY";

/// @brief One call of explore() or search().
class Search {
public:
    Search(std::string_view scenario, const Options& options,
           const std::function<void()>& body)
        : scenario_(scenario), options_(options), body_(body),
          simulation_(options.max_steps)
    {
    }

    Report run();
    void print_summary() const;
    void print_stacks() { simulation_.print_stacks(); }

private:
    /// Runs the scenario once. Returns whether the search goes on.
    bool run_once(Strategy& strategy, SearchResult& result);
    void search_exhaustively();
    void search_randomly();
    void replay(std::string_view text);
    void add_finding(Finding finding, const std::string& replay_text);
    [[nodiscard]] std::string replay_value(const std::string& replay_text) const
    {
        return scenario_ + "/" + replay_text;
    }

    std::string scenario_;
    const Options& options_;
    const std::function<void()>& body_;
    Simulation simulation_;
    Report report_;
    /// How far the exhaustive search came, for the summary.
    std::string coverage_ = "off";
    bool is_skipped_ = false;
};

Report Search::run()
{
    const char* const wanted = std::getenv(kReplayVariable);
    if (wanted == nullptr || *wanted == '\0') {
        search_exhaustively();
        if (!report_.finding)
            search_randomly();
        return report_;
    }
    const std::string_view text = wanted;
    const std::size_t end_of_name = text.rfind('/');
    if (end_of_name == std::string_view::npos)
        add_finding({FindingKind::BadReplay, "SLANG_SIM_REPLAY has no '/'"}, "");
    else if (text.substr(0, end_of_name) == scenario_)
        replay(text.substr(end_of_name + 1));
    else
        is_skipped_ = true;
    return report_;
}

void Search::add_finding(Finding finding, const std::string& replay_text)
{
    report_.finding = std::move(finding);
    report_.replay = replay_value(replay_text);
}

bool Search::run_once(Strategy& strategy, SearchResult& result)
{
    Simulation::Result outcome = simulation_.run(strategy, body_);
    ++result.runs;
    result.steps += outcome.steps;
    if (!outcome.finding)
        return true;
    add_finding(std::move(*outcome.finding), strategy.replay_text());
    return false;
}

/// @brief Adds the time from here to the end of the scope to a result.
class Stopwatch {
public:
    explicit Stopwatch(SearchResult& result) : result_(result) {}
    ~Stopwatch()
    {
        const std::chrono::duration<double> passed =
            std::chrono::steady_clock::now() - begin_;
        result_.seconds += passed.count();
    }
    Stopwatch(const Stopwatch&) = delete;
    Stopwatch& operator=(const Stopwatch&) = delete;

private:
    SearchResult& result_;
    std::chrono::steady_clock::time_point begin_ = std::chrono::steady_clock::now();
};

std::string crash_text(const std::string& replay_value)
{
    return "The program died in a simulated run. Repeat it with\n  " +
           std::string(kReplayVariable) + "='" + replay_value + "'";
}

/// Allows no preemption at first, then one more each time. The orderings with fewer are
/// tried again, but they are few, and a bug is shown in its simplest form.
void Search::search_exhaustively()
{
    SearchResult& result = report_.exhaustive;
    if (options_.max_exhaustive_runs == 0)
        return;
    const Stopwatch stopwatch(result);
    for (std::uint32_t preemptions = 0; preemptions <= options_.max_preemptions;
         ++preemptions) {
        ExhaustiveStrategy strategy(preemptions);
        const CrashNote note(
            [&] { return crash_text(replay_value(strategy.replay_text())); });
        const std::string bound = "preemptions <= " + std::to_string(preemptions);
        do {
            if (result.runs == options_.max_exhaustive_runs) {
                coverage_ = "NOT COMPLETE, stopped by max_exhaustive_runs at " + bound;
                return;
            }
            coverage_ = "stopped by a finding at " + bound;
            const bool goes_on = run_once(strategy, result);
            if (strategy.has_diverged())
                add_finding({FindingKind::NotDeterministic,
                             "the scenario did something else after the same decisions: "
                             "it uses something that outlives a run, or depends on "
                             "addresses"},
                            strategy.replay_text());
            if (!goes_on || strategy.has_diverged())
                return;
        } while (strategy.begin_next_run());
        coverage_ = "all orderings with " + bound;
    }
    report_.is_complete = true;
}

void Search::search_randomly()
{
    const Stopwatch stopwatch(report_.random);
    RandomStrategy strategy(options_.max_change_points);
    const CrashNote note(
        [&] { return crash_text(replay_value(strategy.replay_text())); });
    for (std::uint32_t i = 0; i < options_.random_runs; ++i) {
        strategy.begin_run(options_.first_seed + i);
        if (!run_once(strategy, report_.random))
            return;
    }
}

void Search::replay(std::string_view text)
{
    const CrashNote note([&] { return crash_text(replay_value(std::string(text))); });
    if (const auto seeded = RandomStrategy::from_replay(text, options_.max_change_points)) {
        run_once(*seeded, report_.random);
    } else if (const auto choices = ExhaustiveStrategy::from_replay(text)) {
        coverage_ = "one run repeated";
        run_once(*choices, report_.exhaustive);
    } else {
        add_finding({FindingKind::BadReplay, "SLANG_SIM_REPLAY is not understood"},
                    std::string(text));
    }
}

double runs_per_second(const SearchResult& result)
{
    return result.seconds > 0 ? static_cast<double>(result.runs) / result.seconds : 0;
}

void Search::print_summary() const
{
    if (is_skipped_) {
        std::printf("sim \"%s\": SKIPPED, %s names another scenario\n", scenario_.c_str(),
                    kReplayVariable);
        return;
    }
    const auto& [exhaustive, random] = std::tie(report_.exhaustive, report_.random);
    std::printf("sim \"%s\": exhaustive %llu runs, %.0f/s (%s); random %llu runs, %.0f/s; "
                "%llu steps\n",
                scenario_.c_str(), static_cast<unsigned long long>(exhaustive.runs),
                runs_per_second(exhaustive), coverage_.c_str(),
                static_cast<unsigned long long>(random.runs), runs_per_second(random),
                static_cast<unsigned long long>(exhaustive.steps + random.steps));
}

} // namespace

Report explore(std::string_view scenario, const Options& options,
               const std::function<void()>& body)
{
    Search search(scenario, options, body);
    Report report = search.run();
    search.print_summary();
    if (report.finding) {
        search.print_stacks();
        // Printed here, since Catch2 breaks long lines and the value could not be copied
        std::fprintf(stderr,
                     "Repeat this run with\n  %s='%s'\n"
                     "(Memory that its threads owned may be reported as leaked at the "
                     "end.)\n",
                     kReplayVariable, report.replay.c_str());
        // Not FAIL: without exceptions it ends the whole program
        FAIL_CHECK("scenario \"" << scenario << "\": " << report.finding->message);
    } else {
        SUCCEED();
    }
    return report;
}

Report search(std::string_view scenario, const Options& options,
              const std::function<void()>& body)
{
#if SLANG_HAS_ASAN
    // The run that finds the bug does not clean up
    const __lsan::ScopedDisabler expects_leaks;
#endif
    Search search(scenario, options, body);
    Report report = search.run();
    search.print_summary();
    return report;
}

std::uint32_t choose(std::uint32_t alternatives)
{
    Simulation* const run = Simulation::current();
    return run == nullptr ? 0 : run->choose(alternatives);
}

void let_time_pass(std::int64_t nanoseconds)
{
    if (Simulation* const run = Simulation::current())
        run->block({.kind = WaitKind::Time}, run->now_ns() + nanoseconds);
}

void check_failed(const char* condition, const char* file, int line)
{
    const std::string message = std::string("failed SIM_CHECK(") + condition + ") at " +
                                file + ":" + std::to_string(line);
    if (Simulation* const run = Simulation::current())
        run->fail(FindingKind::CheckFailed, message);
    std::fprintf(stderr, "outside of a scenario: %s\n", message.c_str());
    std::abort();
}

} // namespace slang::rt::sim
