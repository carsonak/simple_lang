/// @file
/// @brief Tests of `slangc test`: what it finds, runs, and reports.

#include "slang/driver/driver.hpp"
#include "slang/module/module_graph.hpp"
#include "slang/support/process.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {

namespace fs = std::filesystem;
using slang::driver::Command;
using slang::driver::DriverOptions;

/// @brief A project in a directory that is removed with its scope.
class Project {
public:
  Project() : path_(fs::temp_directory_path() / std::format("slang-test-command-{}", ::getpid())) {
    fs::remove_all(path_);
    write("slang.toml", "[package]\nname = \"p\"\nentry = \"src\"\n");
  }

  Project(const Project&) = delete;
  Project& operator=(const Project&) = delete;

  ~Project() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }

  /// @brief Writes a file, with the directories it needs.
  /// @param name Path in the project.
  /// @param text Its content.
  void write(const std::string& name, std::string_view text) const {
    fs::create_directories((path_ / name).parent_path());
    std::ofstream(path_ / name) << text;
  }

  /// @brief Returns the path of a file of the project.
  /// @param name Path in the project.
  [[nodiscard]] std::string at(const std::string& name) const {
    return (path_ / name).string();
  }

private:
  fs::path path_;
};

/// @brief What `slangc test` printed.
struct Outcome {
  int status = 0;  ///< Exit status.
  std::string out; ///< Standard output.
  std::string err; ///< Standard error.
};

/// @brief Runs `slangc test`.
/// @param paths Its arguments.
/// @param filter Value of `--filter`.
/// @param timeout Value of `--timeout`.
/// @param fail_fast Whether `--fail-fast` is given.
/// @param level How much to optimise.
Outcome run_tests(std::vector<std::string> paths, std::string filter = {},
                  std::chrono::seconds timeout = std::chrono::seconds(10), bool fail_fast = false,
                  slang::codegen::OptLevel level = slang::codegen::OptLevel::O0) {
  DriverOptions options;
  options.command = Command::Test;
  options.input_files = std::move(paths);
  options.test_filter = std::move(filter);
  options.test_timeout = timeout;
  options.fail_fast = fail_fast;
  options.opt_level = level;
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  const int status = slang::driver::Driver(options).run(in, out, err);
  return {.status = status, .out = out.str(), .err = err.str()};
}

} // namespace

TEST_CASE("slangc test reports each failing test and counts them", "[driver][test_command]") {
  const Project project;
  project.write("src/util/util.sl", "fun two() -> i64 { return 2; }\n");
  project.write("src/util/util_test.sl", R"(import std.core;
@[test] fun passes() { assert(two() == 2); }
@[test] fun asserts() { println("before"); assert(two() == 3); }
@[test] fun errs() -> core.Result![(), str] { return core.Result.Err("bad"); }
@[test] @[traps("RT0010")] fun no_trap() { }
@[test] @[traps("RT0010")] fun other_trap() { panic("x"); }
@[test] @[traps("RT0014")] fun right_trap() { panic("x"); }
@[test] fun endless() { for { println("again"); } }
)");
  const Outcome all = run_tests({project.at("")}, {}, std::chrono::seconds(3));
  CHECK(all.status == 1);
  CHECK(all.err.empty());
  CHECK(all.out.ends_with("\n2 passed, 5 failed\n"));
  const auto reports = [&all](std::string_view name, std::string_view how) {
    const std::size_t at = all.out.find(std::format("FAILED util.{} (", name));
    return at != std::string::npos &&
           std::string_view(all.out).substr(at, all.out.find('\n', at) - at).ends_with(how);
  };
  CHECK(reports("asserts", ":3): stopped with RT0015"));
  CHECK(all.out.contains("\n    before\n"));
  CHECK(reports("errs", ":4): ended with exit status 1"));
  CHECK(reports("no_trap", "ended with exit status 0, not with RT0010"));
  CHECK(reports("other_trap", "stopped with RT0014, not with RT0010"));
  CHECK(reports("endless", "ran for more than 3 s"));
  CHECK(all.out.size() < 10'000);

  const Outcome one = run_tests({project.at("src")}, "util.passes");
  CHECK(one.status == 0);
  CHECK(one.out == "1 passed\n");
}

TEST_CASE("Tests can be optimised", "[driver][test_command]") {
  using slang::codegen::OptLevel;
  const Project project;
  project.write("src/util/util.sl", "fun two() -> i64 { return 2; }\n");
  project.write("src/util/util_test.sl", R"(@[test] fun passes() { check(two() == 2); }
@[test] fun fails() { check(two() == 3); }
)");
  for (const OptLevel level : {OptLevel::O1, OptLevel::O2, OptLevel::O3}) {
    const Outcome all =
        run_tests({project.at("")}, {}, std::chrono::seconds(10), /*fail_fast=*/false, level);
    CHECK(all.status == 1);
    CHECK(all.err.empty());
    CHECK(all.out.ends_with("\n1 passed, 1 failed\n"));
  }
}

TEST_CASE("A failed assert in a test shows the calls that led to it",
          "[driver][test_command][trace]") {
  const Project project;
  project.write("src/util/util.sl", "fun two() -> i64 { return 2; }\n");
  project.write("src/util/util_test.sl", R"(fun helper(x: i64) { assert(x == two()); }
@[test] fun calls() { helper(3); }
)");
  const Outcome all = run_tests({project.at("")});
  CHECK(all.status == 1);
  CHECK(all.out.contains("      at util.helper (util_test.sl:1)\n"
                         "      at util.calls (util_test.sl:2)\n"));
}

TEST_CASE("A failed check is recorded and the test goes on", "[driver][test_command]") {
  const Project project;
  project.write("src/c/c_test.sl", R"(import std.core;
fun one(n: i64) { check(n == 1, msg: f"n is {n}"); }
@[test] fun fine() { check(true); one(1); }
@[test] fun table() { for n <- [1, 2, 3] { one(n); } println("the end"); }
@[test] fun then_stops() { one(4); assert(1 == 2); }
@[test] @[traps("RT0015")] fun expected_stop() { one(5); assert(1 == 2); }
@[test] @[traps("RT0015")] fun no_stop() { one(6); }
@[test] fun elsewhere() { const t = cor one(7); wait t; }
@[test] fun err() -> Result![(), str] { one(8); return Result.Err("bad"); }
@[test] fun moved() {
    const s = String("a");
    const keep = fun(t: String) -> String { return t; };
    check(1 == 2, msg: keep(String(s as str))[..]);
    println(s[..]);
}
)");
  const Outcome all = run_tests({project.at("")});
  INFO(all.out << all.err);
  CHECK(all.status == 1);
  CHECK(all.out.ends_with("\n1 passed, 7 failed\n"));
  CHECK(all.out.contains(":4): 2 checks failed\n"));
  CHECK(all.out.contains("check failed: n == 1\n"));
  CHECK(all.out.contains("left:  2\n"));
  CHECK(all.out.contains("n is 3\n"));
  CHECK(all.out.contains("\n    the end\n"));
  CHECK(all.out.contains(":5): 1 check failed, and it stopped with RT0015\n"));
  CHECK(all.out.contains(":6): 1 check failed\n"));
  CHECK(all.out.contains(":7): 1 check failed\n"));
  CHECK(all.out.contains(":8): 1 check failed\n"));
  CHECK(all.out.contains("error: bad\n"));
}

TEST_CASE("A test that leaves a coroutine waiting fails", "[driver][test_command][timing]") {
  const Project project;
  project.write("src/c/c_test.sl", R"(import std.time;
fun receive(ch: Chan![i64]) { _ = <-ch; }
fun nap() { time.sleep(time.millis(5)); }
@[test] fun left_behind() { const ch = Chan![i64](); cor receive(ch.dup()); }
@[test] fun ends_soon() { cor nap(); }
@[test] fun is_told() {
    const ch = Chan![i64]();
    cor receive(ch.dup());
    ch <- 1;
}
@[test] fun waits_for_it() { const ch = Chan![i64](); wait cor receive(ch.dup()); }
)");
  const Outcome all = run_tests({project.at("")});
  INFO(all.out << all.err);
  CHECK(all.status == 1);
  CHECK(all.out.ends_with("\n2 passed, 2 failed\n"));
  CHECK(all.out.contains("c_test.sl:4): stopped with RT0027\n"));
  CHECK(all.out.contains("c_test.sl:11): stopped with RT0026\n"));
}

TEST_CASE("A test that leaves a coroutine running fails", "[driver][test_command][timing]") {
  const Project project;
  project.write("src/c/c_test.sl", R"(extern "C" fun usleep(microseconds: u32) -> i32;
@[unsafe]
fun hang() { for { _ = usleep(100000); } }
struct Stuck { fun drop(self: *mut Self) { hang(); } }
fun never_ends(has_begun: Chan![i64]) { const _stuck = Stuck.{}; has_begun <- 1; }
@[test] fun leaves_it() { const ch = Chan![i64](cap: 1); cor never_ends(ch.dup()); _ = <-ch; }
)");
  ::setenv("SLANG_EXIT_TIMEOUT_MS", "600", 1);
  const Outcome all = run_tests({project.at("")});
  ::unsetenv("SLANG_EXIT_TIMEOUT_MS");
  INFO(all.out << all.err);
  CHECK(all.status == 1);
  CHECK(all.out.ends_with("\n0 passed, 1 failed\n"));
  CHECK(all.out.contains("c_test.sl:6): stopped with RT0027\n"));
}

// With the usual limit of seconds: a loaded machine may let a thread wait for longer than the
// 0.6 s above, and then a coroutine that does end seems to be stuck.
TEST_CASE("A test may leave a coroutine running that can be cancelled",
          "[driver][test_command][timing]") {
  const Project project;
  project.write("src/c/c_test.sl", R"(
fun ends_soon(has_begun: Chan![i64]) { has_begun <- 1; for { yield; } }
@[test] fun can_be_cancelled() { const ch = Chan![i64](cap: 1); cor ends_soon(ch.dup()); _ = <-ch; }
)");
  const Outcome all = run_tests({project.at("")});
  INFO(all.out << all.err);
  CHECK(all.status == 0);
  CHECK(all.out == "1 passed\n");
}

TEST_CASE("Programs that a test leaves behind are ended", "[driver][test_command][timing]") {
  const Project project;
  // Whoever has the lock file open keeps the lock; it is free once all have ended.
  project.write("src/c/c_test.sl", R"(import std.process;
@[test] @[traps("RT0015")] fun stops() {
    const child = process.start(["sh", "-c", "exec 9>lock; flock 9; echo; exec sleep 600"], stdout: process.Stream.Pipe);
    match move child {
        Result.Ok(given) => {
            var program = move given;
            match program.stdout.take() {
                Option.Some(from) => {
                    var one: [1]u8 = [0];
                    var pipe = move from;
                    _ = pipe.read(one[..]);
                },
                Option.None => {},
            }
            assert(program.id() < 0);
        },
        Result.Err(_) => {},
    }
}
)");
  const Outcome all = run_tests({project.at("")});
  INFO(all.out << all.err);
  CHECK(all.status == 0);
  const auto lock = slang::support::run_process(
      {.args = {"flock", "-w", "20", project.at("src/c/lock"), "true"}});
  REQUIRE(lock.has_value());
  CHECK(lock->succeeded());
}

TEST_CASE("A lot of output hides neither a failed check nor the reason of a stop",
          "[driver][test_command]") {
  const Project project;
  project.write("src/c/c_test.sl", R"(import std.core;
fun noise() { for i <- 0..20000 { eprintln(f"line {i}"); } }
fun many() { for i <- 0..200 { check(i < 0); } }
@[test] @[traps("RT0015")] fun hidden() { noise(); check(false); assert(false); }
@[test] fun reason() { noise(); assert(1 == 2); }
@[test] fun threads() {
    const a = cor many(); const b = cor many(); const c = cor many();
    wait a; wait b; wait c;
}
@[test] fun only_text() { eprintln("check failed: not really"); }
)");
  const Outcome all = run_tests({project.at("")});
  INFO(all.out << all.err);
  CHECK(all.out.contains(":4): 1 check failed\n"));
  CHECK(all.out.contains(":5): stopped with RT0015\n"));
  CHECK(all.out.contains("assertion failed: 1 == 2"));
  CHECK(all.out.contains(":6): 600 checks failed\n"));
  CHECK(all.out.ends_with("\n1 passed, 3 failed\n"));
}

TEST_CASE("With --fail-fast the first failure ends all tests", "[driver][test_command]") {
  const Project project;
  std::string text = "@[test] fun a() { check(1 == 2); println(\"more\"); }\n";
  for (int i = 0; i < 40; ++i)
    text += std::format("@[test] fun t{}() {{ for {{ }} }}\n", i);
  project.write("src/c/c_test.sl", text);
  const auto start = std::chrono::steady_clock::now();
  const Outcome all = run_tests({project.at("")}, {}, std::chrono::seconds(60), true);
  INFO(all.out << all.err);
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(50));
  CHECK(all.status == 1);
  CHECK(all.out.ends_with("\n0 passed, 1 failed, 40 not run\n"));
  CHECK_FALSE(all.out.contains("more"));
}

TEST_CASE("The directory of a test is gone after it", "[driver][test_command]") {
  const Project project;
  project.write("src/d/d_test.sl", R"(import std.fs;
import std.testing;
fun fill() {
    const path = f"{testing.temp_dir()}/file";
    assert(fs.write_all(path as str, b"x").is_ok());
    println(f"at {testing.temp_dir()}");
    assert(fs.read_text("missing").is_ok());
}
@[test] fun stops() { fill(); }
@[test] fun endless() { println(f"at {testing.temp_dir()}"); for { } }
)");
  const Outcome all = run_tests({project.at("")}, {}, std::chrono::seconds(3));
  INFO(all.out << all.err);
  CHECK(all.out.ends_with("\n0 passed, 2 failed\n"));
  std::size_t found = 0;
  for (std::size_t at = all.out.find("at /"); at != std::string::npos;
       at = all.out.find("at /", at + 1)) {
    const fs::path path = all.out.substr(at + 3, all.out.find('\n', at) - at - 3);
    CHECK_FALSE(fs::exists(path));
    ++found;
  }
  CHECK(found >= 2);
}

TEST_CASE("slangc test accepts --jobs and rejects invalid values", "[driver][test]") {
  Project project;
  project.write("src/j/j_test.sl", R"(
@[test] fun a() { assert(1 + 1 == 2); }
@[test] fun b() { assert(2 + 2 == 4); }
)");
  const std::string path = project.at("");
  {
    const std::array<const char*, 5> argv{"slangc", "test", "--jobs", "1", path.c_str()};
    const auto parsed = slang::driver::parse_cli_args(static_cast<int>(argv.size()), argv.data());
    REQUIRE(parsed.has_value());
    CHECK(parsed->test_jobs == 1);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(slang::driver::Driver(*parsed).run(in, out, err) == 0);
    CHECK(out.str().ends_with("2 passed\n"));
  }
  {
    const std::array<const char*, 5> argv{"slangc", "test", "--jobs", "0", path.c_str()};
    const auto parsed = slang::driver::parse_cli_args(static_cast<int>(argv.size()), argv.data());
    CHECK_FALSE(parsed.has_value());
  }
}

TEST_CASE("slangc test finds the tests that its arguments name", "[driver][test_command]") {
  const Project project;
  project.write("src/main.sl", "fun main() { }\n");
  project.write("src/main_test.sl", "@[test] fun a() { main(); }\n");
  project.write("src/b/b.sl", "pub fun b() -> i64 { return 1; }\n");
  project.write("src/b/one_test.sl", "@[test] fun c() { assert(b() == 1); }\n");
  project.write("src/b/two_test.sl", "@[test] fun d() { }\n@[test] fun e() { }\n");
  // Not part of this project
  project.write("src/inner/slang.toml", "[package]\nname = \"i\"\n");
  project.write("src/inner/x_test.sl", "broken");
  project.write("src/.hidden/x_test.sl", "broken");
  const auto passed = [](std::vector<std::string> paths) {
    const Outcome result = run_tests(std::move(paths));
    CHECK(result.err.empty());
    return result.out;
  };
  CHECK(passed({project.at("")}) == "4 passed\n");
  CHECK(passed({project.at("src/b")}) == "3 passed\n");
  CHECK(passed({project.at("src/b/two_test.sl")}) == "2 passed\n");
  CHECK(passed({project.at("src/b/two_test.sl"), project.at("src/main_test.sl")}) == "3 passed\n");
  // Other commands do not see test files.
  const auto files = slang::module::discover_module_files(project.at("src/b"));
  REQUIRE(files.has_value());
  CHECK(files->size() == 1);

  CHECK(run_tests({project.at("src/b")}, "nothing").status == 1);
  CHECK(run_tests({project.at("src/b/b.sl")}).status == 1);
  CHECK(run_tests({project.at("missing")}).status == 1);
  CHECK(run_tests({project.at("src/inner")}).status == 1);

  project.write("none/none.sl", "");
  const Outcome none = run_tests({project.at("none")});
  CHECK(none.status == 0);
  CHECK(none.out == "no tests found\n");
}

TEST_CASE("Only slangc test takes test files and their options", "[driver][test_command]") {
  const auto parse = [](std::vector<const char*> args) {
    args.insert(args.begin(), "slangc");
    return slang::driver::parse_cli_args(static_cast<int>(args.size()), args.data());
  };
  const auto options = parse({"test", "a", "b_test.sl", "--filter=x", "--timeout", "3", "-O3"});
  REQUIRE(options.has_value());
  CHECK(options->command == Command::Test);
  CHECK(options->input_files.size() == 2);
  CHECK(options->test_filter == "x");
  CHECK(options->test_timeout == std::chrono::seconds(3));
  CHECK(parse({"test"}).has_value());
  for (const char* time : {"--timeout=", "--timeout=1s", "--timeout=-1"})
    CHECK_FALSE(parse({"test", time}).has_value());
  CHECK_FALSE(parse({"run", "a.sl", "--filter=x"}).has_value());
  CHECK_FALSE(parse({"run", "a.sl", "--fail-fast"}).has_value());
  CHECK(parse({"test", "--fail-fast"})->fail_fast);
  for (const char* command : {"run", "build", "check"})
    CHECK_FALSE(parse({command, "a_test.sl"}).has_value());
}
