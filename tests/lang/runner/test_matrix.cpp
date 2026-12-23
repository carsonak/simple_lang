/// @file
/// @brief Tests of `//@ matrix:` lines: what they mean, and what a program that fails with one
///        setting reports.

#include "lang_test.hpp"
#include "matrix.hpp"
#include "test_dir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

using namespace slang::lang_test;

namespace {

/// Stands in for the compiler where only the runner is tested, and takes no time to build: the
/// lines of a test after its header are a shell script.
constexpr std::string_view kScriptCompiler = R"(#!/bin/sh
for arg; do case "$arg" in *.sl) source="$arg" ;; esac; done
script() { echo '#!/bin/sh'; sed '/^\/\//d' "$source"; }
case "$1" in
  run) script > in_compiler; exec sh in_compiler ;;
  build) script > "$3"; chmod +x "$3" ;;
esac
)";

/// @brief Runs a shell script as the test `a.run.sl`.
/// @param text Header lines and the script.
/// @param output What it must print.
/// @param tools Settings, such as a sanitizer.
/// @return The report, joined to one text; empty when the test passed.
std::string run_script(std::string_view text, std::string_view output, Tools tools = {}) {
  const TestDir dir("slang_runner_matrix");
  dir.write("a.out", output);
  tools.slangc = dir.write("slangc", kScriptCompiler);
  std::filesystem::permissions(tools.slangc, std::filesystem::perms::owner_all);
  return TestDir::run_at(dir.write("a.run.sl", text), tools);
}

/// @brief Counts how often a text contains another.
/// @param text Text to search.
/// @param part Text to count.
/// @return The number.
std::size_t count_of(std::string_view text, std::string_view part) {
  std::size_t count = 0;
  for (std::size_t at = text.find(part); at != std::string_view::npos;
       at = text.find(part, at + part.size()))
    ++count;
  return count;
}

/// @brief Reads one line of a matrix.
/// @param parts Its words.
/// @return The settings as `describe` names them, with their level.
std::vector<std::string> settings_of(const std::vector<std::string>& parts) {
  std::vector<Setting> matrix;
  REQUIRE(add_matrix_line(parts, matrix).has_value());
  std::vector<std::string> names;
  names.reserve(matrix.size());
  for (const Setting& setting : matrix)
    names.push_back("-O" + std::to_string(setting.level) + " " + describe(setting));
  return names;
}

} // namespace

TEST_CASE("A matrix line gives every combination of its values", "[lang-runner]") {
  using Names = std::vector<std::string>;
  CHECK(settings_of({"workers=1,2", "monitor=on,off", "level=3"}) ==
        Names{"-O3 workers=1 monitor=on", "-O3 workers=1 monitor=off", "-O3 workers=2 monitor=on",
              "-O3 workers=2 monitor=off"});
  // Unoptimised and optimised, unless the line says otherwise.
  CHECK(settings_of({"seed=7"}) == Names{"-O0 seed=7", "-O3 seed=7"});
  CHECK(settings_of({"level=0,1,2,3"}).size() == 4);

  // Lines add up, and what they have in common runs once.
  std::vector<Setting> matrix;
  REQUIRE(add_matrix_line(std::vector<std::string>{"workers=1", "level=0"}, matrix));
  REQUIRE(add_matrix_line(std::vector<std::string>{"workers=1,4", "level=0"}, matrix));
  CHECK(matrix.size() == 2);
}

TEST_CASE("A setting sets or removes every variable of the scheduler", "[lang-runner]") {
  using Changes = std::vector<std::string>;
  CHECK(environment({}) == Changes{"SLANG_WORKERS", "SLANG_NO_MONITOR", "SLANG_SCHED_SEED"});
  CHECK(environment({.workers = 4, .monitor = false, .seed = 9}) ==
        Changes{"SLANG_WORKERS=4", "SLANG_NO_MONITOR=1", "SLANG_SCHED_SEED=9"});
  CHECK(environment({.monitor = true})[1] == "SLANG_NO_MONITOR");
}

TEST_CASE("Wrong matrix lines are problems", "[lang-runner]") {
  const TestDir dir("slang_runner_matrix_lines");
  const std::string main = "\nfun main() {}\n";
  for (const std::string line :
       {"workers=0", "workers=", "workers", "workers=1,", "workers=two", "monitor=yes", "seed=0",
        "level=4", "threads=1", "4", "workers=1 workers=2"}) {
    CAPTURE(line);
    const auto test = read_test(dir.write("a.run.sl", std::format("//@ matrix: {}{}", line, main)));
    REQUIRE_FALSE(test.has_value());
    CHECK(test.error().contains("a.run.sl:1: "));
  }
  // Only programs that run have settings to run with.
  const std::string line = "//@ matrix: workers=1" + main;
  CHECK_FALSE(read_test(dir.write("a.ok.sl", line)).has_value());
  CHECK(read_test(dir.write("a.trap.sl", "//@ trap: RT0001\n" + line)).has_value());
}

TEST_CASE("A program runs with each setting of its matrix", "[lang-runner]") {
  // It fails in all of them, so that the report shows what each run saw.
  const TestDir dir("slang_runner_matrix");
  const std::string report = dir.run("a.run.sl", R"(//@ matrix: workers=3 monitor=on,off level=3
import std.env;
fun has(name: str, value: str) -> bool {
    return match env.get(name) {
        Option.Some(text) => (text as str) == value,
        Option.None => false,
    };
}
fun main() -> i64 {
    if not has("SLANG_WORKERS", "3") { return 0; }
    return if has("SLANG_NO_MONITOR", "1") { yield 8; } else { yield 7; };
}
)");
  CAPTURE(report);
  CHECK(report.contains("built with -O3, workers=3 monitor=on: "
                        "ended with exit status 7, not 0"));
  CHECK(report.contains("built with -O3, workers=3 monitor=off: "
                        "ended with exit status 8, not 0"));
  CHECK_FALSE(report.contains("slangc run"));
}

TEST_CASE("A matrix names each setting that fails, and only the first in full", "[lang-runner]") {
  const std::string program = "//@ matrix: workers=1,2,4\n"
                              "case \"$SLANG_WORKERS\" in\n"
                              "  2 | 4) echo many ;;\n"
                              "  *) echo few ;;\n"
                              "esac\n";
  const std::string report = run_script(program, "few\n");
  CAPTURE(report);
  for (const std::string_view setting :
       {"-O0, workers=2", "-O0, workers=4", "-O3, workers=2", "-O3, workers=4"})
    CHECK(report.contains("built with " + std::string(setting) + ": line 1 of the output"));
  CHECK_FALSE(report.contains("workers=1"));
  CHECK(count_of(report, "  many") == 1);
  // Rewriting the output does not hide that the settings differ.
  CHECK(run_script(program, "old\n", {.bless = true}).contains("workers=2"));
}

TEST_CASE("A setting that hangs is run once and ends the test", "[lang-runner]") {
  // On a busy machine, merely starting the others has taken 2 s
  CHECK(run_script("//@ timeout: 10\n//@ matrix: workers=1,2,3\n"
                   "if [ \"$SLANG_WORKERS\" = 2 ]; then sleep 60; fi\n",
                   "") == "built with -O0, workers=2: ran for more than 10 s\n");
}

TEST_CASE("Further rounds find what goes wrong only now and then", "[lang-runner]") {
  // It fails when its setting comes for the third time.
  const TestDir dir("slang_runner_rounds");
  const std::string count = dir.write("count", "").string();
  const std::string program = "//@ matrix: workers=2 level=3\n"
                              "[ -n \"$SLANG_WORKERS\" ] || exit 0\n"
                              "echo x >> " +
                              count + "\n[ $(wc -l < " + count + ") != 3 ]\n";
  CHECK(run_script(program, "") == "");
  std::filesystem::resize_file(count, 0);
  CHECK(run_script(program, "", {.rounds = 5}) == "built with -O3, workers=2: "
                                                  "ended with exit status 1, not 0\n");
  CHECK(std::filesystem::file_size(count) == 6); // three lines: it stops with the first report
}

TEST_CASE("A matrix also applies to programs built with a sanitizer", "[lang-runner]") {
  // They are all built at one level, so the two levels are the same setting.
  const std::string report =
      run_script("//@ matrix: workers=2 level=0,3\n[ \"$SLANG_WORKERS\" != 2 ]\n", "",
                 {.sanitizer = "--asan"});
  CAPTURE(report);
  CHECK(report == "built with -O1 --asan, workers=2: "
                  "ended with exit status 1, not 0\n");
  // A level in the test's own flags stays.
  CHECK(run_script("//@ flags: -O0\n//@ matrix: workers=2 level=3\n"
                   "[ \"$SLANG_WORKERS\" != 2 ]\n",
                   "")
            .starts_with("built with -O0, workers=2: "));
}
