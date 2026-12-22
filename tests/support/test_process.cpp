/// @file
/// @brief Tests of slang::support::run_process.

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <string>

#include "slang/support/process.hpp"
#include "temp_dir.hpp"

using slang::support::ProcessResult;
using slang::support::run_process;

namespace {

/// @brief Runs a shell script.
/// @param script The script.
/// @param input Its standard input.
/// @param timeout Time limit, or 0.
/// @return How it ended.
ProcessResult run_script(const std::string& script, std::string input = {},
                         std::chrono::milliseconds timeout = {})
{
    const auto result = run_process(
        {.args = {"sh", "-c", script}, .input = std::move(input), .timeout = timeout});
    REQUIRE(result.has_value());
    return *result;
}

} // namespace

TEST_CASE("Processes report how they ended and what they printed", "[process]")
{
    const ProcessResult good = run_script("echo out; echo err >&2");
    CHECK(good.succeeded());
    CHECK(good.out == "out\n");
    CHECK(good.err == "err\n");

    const ProcessResult bad = run_script("exit 3");
    CHECK_FALSE(bad.succeeded());
    CHECK(bad.status == 3);
    CHECK(bad.describe() == "exit status 3");

    const ProcessResult killed = run_script("kill -ABRT $$");
    CHECK_FALSE(killed.succeeded());
    CHECK(killed.signal == SIGABRT);

    CHECK_FALSE(run_process({.args = {"/no/such/program"}}).has_value());
    CHECK_FALSE(run_process({.args = {}}).has_value());
}

TEST_CASE("Processes get input and can print more than a pipe holds",
          "[process]")
{
    CHECK(run_script("cat").out.empty());
    const std::string big(1'000'000, 'x');
    const ProcessResult echoed = run_script("tee /dev/stderr", big);
    CHECK(echoed.out == big);
    CHECK(echoed.err == big);
    // The program may leave its input unread.
    CHECK(run_script("exit 0", big).succeeded());

    const auto moved = run_process({.args = {"pwd"}, .directory = "/"});
    REQUIRE(moved.has_value());
    CHECK(moved->out == "/\n");
}

TEST_CASE("Processes get a changed environment", "[process]")
{
    const std::string print = "echo \"$SLANG_A,$SLANG_B,${SLANG_C-unset}\"";
    ::setenv("SLANG_A", "old", 1);
    ::setenv("SLANG_C", "kept", 1);
    const auto changed = run_process(
        {.args = {"sh", "-c", print},
         .environment = {"SLANG_A=1", "SLANG_B=x=y", "SLANG_C"}});
    REQUIRE(changed.has_value());
    CHECK(changed->out == "1,x=y,unset\n");
    // This process keeps its own.
    CHECK(run_script(print).out == "old,,kept\n");
    ::unsetenv("SLANG_A");
    ::unsetenv("SLANG_C");
}

TEST_CASE("Processes that run too long are killed with their children",
          "[process]")
{
    using namespace std::chrono_literals;
    const auto start = std::chrono::steady_clock::now();
    const ProcessResult slow = run_script("echo begun; sleep 60 & sleep 60", {}, 1000ms);
    CHECK(slow.timed_out);
    CHECK_FALSE(slow.succeeded());
    CHECK(slow.out == "begun\n");

    // Also when it never stops printing.
    const auto noisy = run_process({.args = {"yes"},
                                    .timeout = 1000ms,
                                    .output_limit = 1000});
    REQUIRE(noisy.has_value());
    CHECK(noisy->timed_out);
    CHECK(noisy->out.size() == 1000);

    // The end is what tells why it stopped.
    const auto last = run_process({.args = {"sh", "-c", "seq 100000; echo end"},
                                   .output_limit = 10});
    REQUIRE(last.has_value());
    CHECK(last->out == "00000\nend\n");

    // A program has ended even when a child of it still holds the output open.
    const ProcessResult left = run_script("sleep 60 & echo $!");
    CHECK(left.succeeded());
    CHECK(std::chrono::steady_clock::now() - start < 10s);
    // The child is killed, also after a normal end. The system may need a moment.
    const std::string is_ended =
        "case $(cut -d' ' -f3 /proc/" + left.out.substr(0, left.out.find('\n')) +
        "/stat 2>/dev/null) in ''|Z|X) exit 0;; esac; exit 1";
    bool is_gone = false;
    while (!is_gone && std::chrono::steady_clock::now() - start < 20s)
        is_gone = run_script(is_ended).succeeded();
    CHECK(is_gone);
}

TEST_CASE("unique_temp_dir produces distinct paths with prefix and pid",
          "[process]")
{
    const auto a = slang::test_support::unique_temp_dir("slang_utd");
    const auto b = slang::test_support::unique_temp_dir("slang_utd");
    CHECK(a != b);
    CHECK(a.filename().string().starts_with("slang_utd_"));
    CHECK(a.filename().string().contains(std::to_string(::getpid())));
}
