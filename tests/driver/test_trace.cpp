/// @file
/// @brief What a trap prints of the calls that led to it, at each level of
///        `--trace`.

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>

#include "slang/driver/driver.hpp"
#include "std_program.hpp"

using slang::driver::DriverOptions;
using slang::driver::TraceLevel;

namespace {

/// @brief A trap three calls below `main`.
constexpr const char* kDeep = R"SL(fun c(v: []i64, i: usize) -> i64 { return v[i]; }
fun b(v: []i64, i: usize) -> i64 { return c(v, i) + 1; }
fun a(v: []i64) -> i64 { return b(v, 9); }
fun main() {
    const arr = [1, 2, 3];
    println(a(arr[..]));
}
)SL";

/// @brief Runs the program and checks its standard error with a shell test.
/// @param name Unique name of the build directory.
/// @param src The program.
/// @param level `--trace`, or none for the default.
/// @param check Shell condition on the file `err`.
/// @return 0 when the condition holds.
int traced(const std::string& name, const char* src, std::optional<TraceLevel> level,
           const std::string& check)
{
    return run_std_program_with(
        name, src, [level](DriverOptions& o) { o.trace = level; },
        "(./program 2> err; " + check + " || { cat err; exit 1; })");
}

} // namespace

TEST_CASE("A trap shows each call with its line", "[driver][trace]")
{
    // -O0 shows lines unless told otherwise.
    CHECK(traced("slang_trace_lines", kDeep, std::nullopt,
                 "grep -qzF '  at c (main.sl:1)\n  at b (main.sl:2)\n  at a (main.sl:3)\n"
                 "  at main (main.sl:6)\n' err") == 0);
}

TEST_CASE("A trap shows only names with --trace=names", "[driver][trace]")
{
    CHECK(traced("slang_trace_names", kDeep, TraceLevel::Names,
                 "grep -qzF '  at c\n  at b\n  at a\n  at main\n' err") == 0);
}

TEST_CASE("A trap shows no calls with --trace=none", "[driver][trace]")
{
    CHECK(traced("slang_trace_none", kDeep, TraceLevel::None,
                 "grep -q 'panic\\[RT0010\\]' err && ! grep -q '  at c' err") == 0);
}

TEST_CASE("A trap in a coroutine shows where it was started", "[driver][trace]")
{
    CHECK(traced("slang_trace_coroutine", R"SL(fun work(n: i64) -> i64 {
    const v = [1, 2];
    return v[n as usize];
}
fun main() {
    const t = cor work(5);
    println(wait t);
}
)SL",
                 std::nullopt,
                 "grep -qzF '  at work (main.sl:3)\n  in a coroutine started here:\n"
                 "  at main (main.sl:6)\n' err") == 0);
}
