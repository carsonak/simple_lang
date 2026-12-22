/// @file
/// @brief Programs built with `--asan` and `--race` report mistakes in
///        `@[unsafe]` code, and nothing in correct programs.

#include <catch2/catch_test_macros.hpp>

#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

#include "slang/driver/driver.hpp"
#include "slang/support/process.hpp"

namespace {

using slang::codegen::OptLevel;
using slang::codegen::Sanitizer;

/// @brief Builds a program with a sanitizer and runs it.
/// @param src The program.
/// @param sanitizer What to check it with.
/// @param level How much to optimise.
/// @return How it ended.
slang::support::ProcessResult run_checked(const std::string& src,
                                          Sanitizer sanitizer, OptLevel level)
{
    namespace fs = std::filesystem;
    // Tests run at the same time.
    const fs::path dir = fs::temp_directory_path() /
                         ("slang_test_sanitizers" + std::to_string(::getpid()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    std::ofstream(dir / "main.sl") << src;

    slang::driver::DriverOptions opts;
    opts.command = slang::driver::Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.std_path = SLANG_SOURCE_STD_DIR;
    opts.sanitizer = sanitizer;
    opts.opt_level = level;
    opts.emit_debug_info = true;
    opts.output_path = (dir / "program").string();
    opts.input_files = {(dir / "main.sl").string()};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const int built = slang::driver::Driver(opts).run(in, out, err);
    INFO(err.str());
    REQUIRE(built == 0);
    // Else addr2line may ask a server for the lines of libc.
    ::setenv("DEBUGINFOD_URLS", "", 1);
    auto result = slang::support::run_process(
        {.args = {opts.output_path}, .timeout = std::chrono::seconds(60)});
    fs::remove_all(dir, ec);
    REQUIRE(result.has_value());
    return *std::move(result);
}

/// @brief A program that reads a block of a region after @p before_read.
/// @param before_read Statements between the write and the read.
/// @return Its source.
std::string region_program(const std::string& before_read)
{
    return R"(
extern "C" fun slang_rt_region_new() -> RawPtr;
extern "C" fun slang_rt_region_alloc(r: RawPtr, size: usize, align: usize) -> RawPtr;
extern "C" fun slang_rt_region_free(r: RawPtr, ptr: RawPtr, size: usize);
extern "C" fun slang_rt_region_reset(r: RawPtr);
extern "C" fun slang_rt_region_drop(r: RawPtr);

@[unsafe]
fun use_block() -> i64 {
    const r = slang_rt_region_new();
    const size: usize = 24;
    const align: usize = 8;
    const block = slang_rt_region_alloc(r, size, align);
    const last = ptr_offset(block, 16);
    ptr_write![i64](last, 41);
)" + before_read +
           R"(
    return value + 1;
}
fun main() { println(f"{use_block()}"); }
)";
}

/// @brief A program in which `main` and a task change the same number.
///
/// The race has to be there and be seen in every run. So the two first wait for each other
/// without giving their threads away: work done by one thread after the other is no race.
/// Then one pauses, with nothing that puts the two in an order: ThreadSanitizer can miss
/// accesses at the very same moment.
/// @param body What adds one to `self.at`, seen through a `*Count`.
/// @return Its source.
std::string counter_program(const std::string& body)
{
    return R"(
import std.sync;

struct Count {
    at: i64;
    lock: sync.Mutex![i64];

    pub fun new() -> Count { return Count.{ at: 0, lock: sync.Mutex(0) }; }

    @[unsafe]
    fun add(self: *Self) {
        const at = self.at.& as RawPtr;
)" + body +
           R"(
    }
}
extern "C" fun usleep(microseconds: u32) -> i32;
@[unsafe]
fun meet(arrived: *sync.Atomic![i64], pause: u32) {
    _ = arrived.fetch_add(1);
    for arrived.load() < 2 { }
    _ = usleep(pause);
}
fun work(count: *Count, arrived: *sync.Atomic![i64], pause: u32) -> i64 {
    meet(arrived, pause);
    count.add();
    for i <- 0..1000 {
        if i % 100 == 0 { yield; }
        count.add();
    }
    return 0;
}
fun main() {
    const count = Count();
    const arrived = sync.Atomic![i64]();
    const task = cor work(count.&, arrived.&, 100000);
    _ = work(count.&, arrived.&, 0);
    _ = wait task;
    println(f"{count.at}");
}
)";
}

} // namespace

TEST_CASE("build --asan reports the use of region memory that is gone", "[driver][asan]")
{
    const std::string read = "    const value = ptr_read![i64](last);\n";
    const std::string drop = "    slang_rt_region_drop(r);\n";
    for (const OptLevel level : {OptLevel::O0, OptLevel::O3}) {
        const auto good =
            run_checked(region_program(read + drop), Sanitizer::Address, level);
        INFO(good.err);
        CHECK(good.succeeded());
        CHECK(good.out == "42\n");

        for (const std::string end :
             {"    slang_rt_region_free(r, block, size);\n",
              "    slang_rt_region_reset(r);\n", drop.c_str()}) {
            const auto bad = run_checked(region_program(end + read),
                                         Sanitizer::Address, level);
            INFO(end << bad.err);
            CHECK_FALSE(bad.succeeded());
            CHECK(bad.err.contains("heap-use-after-free"));
            CHECK(bad.err.contains("main.sl:"));
        }
    }
}

TEST_CASE("build --race reports a data race, and no race in a program with a lock",
          "[driver][race]")
{
    const std::string add = "        ptr_write![i64](at, ptr_read![i64](at) + 1);\n";
    for (const OptLevel level : {OptLevel::O0, OptLevel::O3}) {
        const auto good = run_checked(
            counter_program("        const guard = self.lock.lock();\n" + add),
            Sanitizer::Thread, level);
        INFO(good.err);
        CHECK(good.succeeded());
        CHECK(good.out == "2002\n");

        const auto bad =
            run_checked(counter_program(add), Sanitizer::Thread, level);
        INFO(bad.err);
        CHECK_FALSE(bad.succeeded());
        CHECK(bad.err.contains("ThreadSanitizer: data race"));
        CHECK(bad.err.contains("main.sl:"));
    }
}

TEST_CASE("build --race still sees a race between users of different locks", "[driver][race]")
{
    const std::string body = "        const own = sync.Mutex(0);\n"
                             "        const guard = own.lock();\n"
                             "        ptr_write![i64](at, ptr_read![i64](at) + 1);\n";
    const auto bad = run_checked(counter_program(body), Sanitizer::Thread, OptLevel::O0);
    INFO(bad.err);
    CHECK_FALSE(bad.succeeded());
    CHECK(bad.err.contains("ThreadSanitizer: data race"));
}

TEST_CASE("build --race reports locks taken in different orders", "[driver][race]")
{
    // One after the other, so that nobody ever has to wait.
    const auto program = [](const std::string& second) {
        return R"(
import std.sync;
fun both(a: *sync.Mutex![i64], b: *sync.Mutex![i64]) {
    const _first = a.lock();
    const _second = b.lock();
}
fun main() {
    const a = sync.Mutex(1);
    const b = sync.Mutex(2);
    wait cor both(a.&, b.&);
    wait cor both()" + second + R"();
    println("end");
}
)";
    };
    for (const OptLevel level : {OptLevel::O0, OptLevel::O3}) {
        const auto good = run_checked(program("a.&, b.&"), Sanitizer::Thread, level);
        INFO(good.err);
        CHECK(good.succeeded());
        CHECK(good.out == "end\n");
        const auto bad = run_checked(program("b.&, a.&"), Sanitizer::Thread, level);
        INFO(bad.err);
        CHECK_FALSE(bad.succeeded());
        CHECK(bad.err.contains("panic[RT0028]"));
        CHECK(bad.err.contains("main.sl:4"));
        CHECK(bad.err.contains("main.sl:5"));
    }
}
