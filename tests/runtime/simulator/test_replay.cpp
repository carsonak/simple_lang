/// @file
/// @brief A reported run can be repeated, also when it ended the program.

#include "explore.hpp"
#include "slang/support/compiler.h"
#include "sync_layer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <sys/wait.h>
#include <unistd.h>

namespace {

namespace sim = slang::rt::sim;
namespace sync = slang::rt::sync;
using sim::FindingKind;

/// @brief Sets the variable that names the run to repeat, for one scope.
class ReplayVariable {
public:
    /// @brief Sets it.
    /// @param value Its value.
    explicit ReplayVariable(const std::string& value)
    {
        ::setenv("SLANG_SIM_REPLAY", value.c_str(), 1);
    }
    ~ReplayVariable() { ::unsetenv("SLANG_SIM_REPLAY"); }
    ReplayVariable(const ReplayVariable&) = delete;
    ReplayVariable& operator=(const ReplayVariable&) = delete;
};

/// Fails only when the threads alternate and two decisions of the scenario itself go a
/// certain way.
void rare_failure()
{
    sync::Atomic<int> order{0};
    const auto append = [&](int digit) {
        for (int i = 0; i < 2; ++i)
            order.store(order.load() * 4 + digit);
    };
    sim::run_together([&] { append(1); }, [&] { append(2); });
    constexpr int kAlternating = ((1 * 4 + 2) * 4 + 1) * 4 + 2;
    const bool is_unlucky = sim::choose(3) == 2 && sim::choose(2) == 1;
    SIM_CHECK(order.load() != kAlternating || !is_unlucky);
}

/// The receiver frees the message as soon as it is there. The sender looks at it once
/// more, with a plain read.
void use_after_hand_over(bool has_bug)
{
    struct Message {
        int size = 3;
    };
    sync::Atomic<Message*> handed_over{nullptr};
    sync::Signal arrived;
    sync::Atomic<int> sent_bytes{0};
    sim::run_together(
        [&] {
            auto message = std::make_unique<Message>();
            Message* const sent = message.release();
            const int size = sent->size;
            handed_over.store(sent);
            arrived.wake();
            sent_bytes.store(has_bug ? sent->size : size);
        },
        [&] {
            arrived.sleep();
            const std::unique_ptr<Message> message(handed_over.load());
        });
    SIM_CHECK(sent_bytes.load() == 3);
}

/// @brief What a child process wrote to standard error, and how it ended.
struct ChildResult {
    std::string errors;
    bool failed = false;
};

/// @brief Runs a function in a child process, which a crash may end.
/// @param function What to run.
/// @return What came out.
ChildResult run_in_child(const std::function<void()>& function)
{
    int pipe_ends[2] = {};
    REQUIRE(::pipe(pipe_ends) == 0);
    std::fflush(nullptr);
    const pid_t child = ::fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        ::dup2(pipe_ends[1], STDERR_FILENO);
        ::close(pipe_ends[0]);
        ::close(pipe_ends[1]);
        function();
        ::_exit(0);
    }
    ::close(pipe_ends[1]);
    ChildResult result;
    char buffer[4096];
    for (ssize_t count = 0; (count = ::read(pipe_ends[0], buffer, sizeof buffer)) > 0;)
        result.errors.append(buffer, static_cast<std::size_t>(count));
    ::close(pipe_ends[0]);
    int status = 0;
    ::waitpid(child, &status, 0);
    result.failed = status != 0;
    return result;
}

/// @brief The value for the variable in a crash's output.
/// @param errors The output.
/// @return The value, empty if there is none.
std::string printed_replay(const std::string& errors)
{
    const std::string_view before = "SLANG_SIM_REPLAY='";
    const std::size_t begin = errors.find(before);
    if (begin == std::string::npos)
        return "";
    const std::size_t end = errors.find('\'', begin + before.size());
    return errors.substr(begin + before.size(), end - begin - before.size());
}

/// @brief Checks that a scenario ends the program, and does so again when repeated.
/// @param name Name of the scenario.
/// @param expected Part of the output.
/// @param options How to search.
/// @param body The scenario.
void check_crash_repeats(const char* name, const char* expected,
                         const sim::Options& options, const std::function<void()>& body)
{
    const ChildResult first = run_in_child([&] { sim::search(name, options, body); });
    CAPTURE(first.errors);
    CHECK(first.failed);
    CHECK(first.errors.contains(expected));
    const std::string replay = printed_replay(first.errors);
    REQUIRE_FALSE(replay.empty());

    const ReplayVariable variable(replay);
    const ChildResult second = run_in_child([&] { sim::search(name, options, body); });
    CAPTURE(second.errors);
    CHECK(second.failed);
    CHECK(second.errors.contains(expected));
    CHECK(printed_replay(second.errors) == replay);
}

} // namespace

TEST_CASE("replaying a finding gives the same finding", "[simulator]")
{
    sim::Options exhaustive;
    exhaustive.random_runs = 0;
    sim::Options random;
    random.max_exhaustive_runs = 0;
    random.first_seed = 1000;
    random.random_runs = 20'000;
    for (const sim::Options& options : {exhaustive, random}) {
        const sim::Report first = sim::search("rare failure", options, &rare_failure);
        REQUIRE(first.finding);
        CHECK(first.exhaustive.runs + first.random.runs > 1);
        const ReplayVariable variable(first.replay);
        const sim::Report second = sim::search("rare failure", options, &rare_failure);
        REQUIRE(second.finding);
        CHECK(second.finding->kind == FindingKind::CheckFailed);
        CHECK(second.finding->message == first.finding->message);
        CHECK(second.replay == first.replay);
        CHECK(second.exhaustive.runs + second.random.runs == 1);
    }
}

TEST_CASE("a replay skips other scenarios and rejects nonsense", "[simulator]")
{
    {
        const ReplayVariable variable("another scenario/random:1:32");
        const sim::Report report = sim::search("rare failure", {}, &rare_failure);
        CHECK_FALSE(report.finding);
        CHECK(report.exhaustive.runs + report.random.runs == 0);
        CHECK_FALSE(report.is_complete);
    }
    for (const char* value :
         {"no slash", "rare failure/", "rare failure/random:1", "rare failure/random:x:1",
          "rare failure/choices:2:1", "rare failure/choices:2:5=1,3=1"}) {
        CAPTURE(value);
        const ReplayVariable variable(value);
        const sim::Report report = sim::search("rare failure", {}, &rare_failure);
        REQUIRE(report.finding);
        CHECK(report.finding->kind == FindingKind::BadReplay);
    }
}

TEST_CASE("a use after free names the run to repeat", "[simulator]")
{
    sim::explore("hand-over, fixed", {}, [] { use_after_hand_over(false); });
#if SLANG_HAS_ASAN
    sim::Options exhaustive;
    exhaustive.random_runs = 0;
    sim::Options random;
    random.max_exhaustive_runs = 0;
    for (const sim::Options& options : {exhaustive, random})
        check_crash_repeats("hand-over", "heap-use-after-free", options,
                            [] { use_after_hand_over(true); });
#endif
}

TEST_CASE("an abort names the run to repeat", "[simulator]")
{
    check_crash_repeats("abort", "The program died in a simulated run", {}, [] {
        sync::Atomic<int> value{0};
        const auto increment = [&] { value.store(value.load() + 1); };
        sim::run_together(increment, increment);
        if (value.load() != 2)
            std::abort();
    });
}
