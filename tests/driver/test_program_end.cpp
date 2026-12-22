/// @file
/// @brief How built programs end: exit statuses, detached coroutines that take long, and
///        signals in the meantime.

#include <catch2/catch_test_macros.hpp>

#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "slang/driver/driver.hpp"
#include "slang/support/process.hpp"

namespace {

namespace fs = std::filesystem;
using slang::support::ProcessResult;

/// @brief A built program in a directory that is removed with its scope.
class Program {
public:
    explicit Program(const std::string& source)
        : directory_(fs::temp_directory_path() /
                     ("slang_test_program_end" + std::to_string(::getpid())))
    {
        fs::remove_all(directory_);
        fs::create_directories(directory_);
        std::ofstream(directory_ / "main.sl") << source;
        slang::driver::DriverOptions options;
        options.command = slang::driver::Command::Build;
        options.allow_unused = true;
        options.std_path = SLANG_SOURCE_STD_DIR;
        options.output_path = (directory_ / "program").string();
        options.input_files = {(directory_ / "main.sl").string()};
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const int built = slang::driver::Driver(options).run(in, out, err);
        INFO(err.str());
        REQUIRE(built == 0);
    }
    ~Program()
    {
        std::error_code ec;
        fs::remove_all(directory_, ec);
    }
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;

    /// @brief Runs it.
    /// @param environment Variables to set.
    /// @return How it ended.
    [[nodiscard]] ProcessResult run(std::vector<std::string> environment = {}) const
    {
        return run_args({(directory_ / "program").string()}, std::move(environment));
    }

    /// @brief Runs it, and asks it to end once it has reported that it waits.
    /// @param environment Variables to set.
    /// @return How the shell ended, which prints the status of the program.
    [[nodiscard]] ProcessResult run_and_stop(std::vector<std::string> environment) const
    {
        return run_args({"sh", "-c",
                         "./program 2> report & pid=$!; "
                         "until grep -q 'not ended' report; do sleep 0.02; done; "
                         "kill -TERM $pid; wait $pid; echo $?"},
                        std::move(environment));
    }

private:
    [[nodiscard]] ProcessResult run_args(std::vector<std::string> args,
                                         std::vector<std::string> environment) const
    {
        const auto result =
            slang::support::run_process({.args = std::move(args),
                                         .directory = directory_,
                                         .environment = std::move(environment),
                                         .timeout = std::chrono::seconds(60)});
        REQUIRE(result.has_value());
        CHECK_FALSE(result->timed_out);
        return *result;
    }

    fs::path directory_;
};

/// @brief A program that leaves a coroutine behind, and ends with status 7.
/// @param body What the coroutine does after `main` was told that it has begun.
/// @param first What `main` does first.
/// @return Its source.
std::string leaves_behind(const std::string& body, const std::string& first = {})
{
    return R"(
import std.process;
import std.time;
extern "C" fun usleep(microseconds: u32) -> i32;
@[unsafe]
fun block(microseconds: u32) { _ = usleep(microseconds); }

struct Saver {
    microseconds: u32;
    fun drop(self: *mut Self) { block(self.microseconds); println("saved"); }
}
fun hang_forever() { for { block(1000000); } }
fun save_slowly(has_begun: Chan![bool]) {
    const _saver = Saver.{ microseconds: 1500000 };
    has_begun <- true;
    for { yield; }
}
fun left_behind(has_begun: Chan![bool]) {
)" + body + R"(
}
fun main() -> i32 {
)" + first + R"(
    const has_begun = Chan![bool](cap: 1);
    cor left_behind(has_begun.dup());
    _ = <-has_begun;
    println("main ends");
    return 7;
}
)";
}

/// Cannot be cancelled: a destructor that never returns.
constexpr const char* kStuck = R"(
    const _guard = Stuck.{};
    has_begun <- true;
)";
constexpr const char* kStuckType =
    "struct Stuck { fun drop(self: *mut Self) { hang_forever(); } }\n";

} // namespace

TEST_CASE("A program waits for a destructor that takes over a second", "[driver][exit]")
{
    const Program program(leaves_behind("    save_slowly(has_begun);"));
    const ProcessResult result = program.run();
    INFO(result.err);
    CHECK(result.status == 7);
    CHECK(result.out == "main ends\nsaved\n");
    CHECK(result.err.empty());

    // Unless it was told not to wait. It says so.
    const ProcessResult hasty = program.run({"SLANG_EXIT_TIMEOUT_MS=0"});
    CHECK(hasty.status == 7);
    CHECK(hasty.out == "main ends\n");
    CHECK(hasty.err.contains("1 coroutine"));
}

TEST_CASE("A program ends although a coroutine never does, and tells which",
          "[driver][exit]")
{
    const Program program(kStuckType + leaves_behind(kStuck));
    const auto start = std::chrono::steady_clock::now();
    const std::vector<std::string> soon{"SLANG_EXIT_TIMEOUT_MS=400",
                                        "SLANG_EXIT_REPORT_MS=100"};
    const auto with = [&](const std::string& detail) {
        std::vector<std::string> environment = soon;
        environment.push_back("SLANG_EXIT_DETAIL=" + detail);
        ProcessResult result = program.run(environment);
        CHECK(result.status == 7);
        CHECK(result.out == "main ends\n");
        CHECK(result.err.contains("1 coroutine"));
        return result.err;
    };
    const std::string count = with("count");
    INFO(count);
    CHECK_FALSE(count.contains("main.sl"));

    const std::string list = with("list");
    INFO(list);
    CHECK(list.contains("main.sl:")); // where it was started
    CHECK_FALSE(list.contains("hang_forever"));

    const std::string calls = with("calls");
    INFO(calls);
    CHECK(calls.contains("at hang_forever"));
    CHECK(calls.contains("at left_behind"));
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(30));
}

TEST_CASE("A signal ends the wait for coroutines", "[driver][exit]")
{
    const std::vector<std::string> forever{"SLANG_EXIT_TIMEOUT_MS=-1",
                                           "SLANG_EXIT_REPORT_MS=0"};
    // 128 and SIGTERM.
    CHECK(Program(kStuckType + leaves_behind(kStuck)).run_and_stop(forever).out ==
          "main ends\n143\n");
    // Also when the program wanted to receive such requests itself.
    CHECK(Program(kStuckType +
                  leaves_behind(kStuck, "    const _requests = process.stop_requests();"))
              .run_and_stop(forever)
              .out == "main ends\n143\n");
}

TEST_CASE("A program sets how long its end waits", "[driver][exit]")
{
    const Program program(
        kStuckType +
        leaves_behind(kStuck, "    process.set_exit_wait(limit: time.millis(300), "
                              "report_after: time.millis(100), "
                              "detail: process.ExitDetail.Count);"));
    const ProcessResult own = program.run();
    INFO(own.err);
    CHECK(own.status == 7);
    CHECK(own.err.contains("0.3 s"));
    CHECK_FALSE(own.err.contains("main.sl"));
    // Whoever starts it has the last word.
    const ProcessResult other =
        program.run({"SLANG_EXIT_TIMEOUT_MS=200", "SLANG_EXIT_DETAIL=list"});
    INFO(other.err);
    CHECK(other.err.contains("0.2 s"));
    CHECK(other.err.contains("main.sl:"));
}

TEST_CASE("The result of main is the exit status, also when main has waited",
          "[driver][exit]")
{
    CHECK(Program("fun main() -> i32 { return 3; }").run().status == 3);
    CHECK(Program("fun three() -> i32 { yield; return 3; }\n"
                  "fun main() -> i32 { return wait cor three(); }")
              .run()
              .status == 3);
    const ProcessResult failed =
        Program("import std.io;\n"
                "fun fail() -> Result![(), io.IoError] {\n"
                "    yield; return Result.Err(io.IoError.NotFound);\n"
                "}\n"
                "fun main() -> Result![(), io.IoError] { return wait cor fail(); }")
            .run();
    CHECK(failed.status == 1);
    CHECK(failed.err.contains("error: "));
}
