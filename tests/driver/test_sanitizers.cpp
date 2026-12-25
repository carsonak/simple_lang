/// @file
/// @brief Programs built with `--asan` and `--race` report mistakes in `@[unsafe]` code, and
///        nothing in correct programs.

#include "slang/driver/driver.hpp"
#include "slang/support/process.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace {

using slang::codegen::OptLevel;
using slang::codegen::Sanitizer;

/// @brief Builds a program with a sanitizer and runs it.
/// @param src The program.
/// @param sanitizer What to check it with.
/// @param level How much to optimise.
/// @param environment Changes of the environment that it runs in, as `NAME=value`.
/// @return How it ended.
slang::support::ProcessResult run_checked(const std::string& src, Sanitizer sanitizer,
                                          OptLevel level,
                                          const std::vector<std::string>& environment = {}) {
  namespace fs = std::filesystem;
  // Tests run at the same time.
  const fs::path dir =
      fs::temp_directory_path() / ("slang_test_sanitizers" + std::to_string(::getpid()));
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
  auto result = slang::support::run_process({.args = {opts.output_path},
                                             .environment = environment,
                                             .timeout = std::chrono::seconds(60)});
  fs::remove_all(dir, ec);
  REQUIRE(result.has_value());
  return *std::move(result);
}

/// @brief A program that reads a block of a region after @p before_read.
/// @param before_read Statements between the write and the read.
/// @return Its source.
std::string region_program(const std::string& before_read) {
  return R"(
extern "C" fun slang_rt_region_new() -> RawPtr;
extern "C" fun slang_rt_region_alloc(r: RawPtr, size: u64, align: u64) -> RawPtr;
extern "C" fun slang_rt_region_free(r: RawPtr, ptr: RawPtr, size: u64);
extern "C" fun slang_rt_region_reset(r: RawPtr);
extern "C" fun slang_rt_region_drop(r: RawPtr);

@[unsafe]
fun use_block() -> i64 {
    const r = slang_rt_region_new();
    const size: u64 = 24;
    const align: u64 = 8;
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
/// The race has to be there and be seen in every run. So the two first wait for each other without
/// giving their threads away: work done by one thread after the other is no race. Then one pauses,
/// with nothing that puts the two in an order: ThreadSanitizer can miss accesses at the very same
/// moment.
/// @param body What adds one to `self.at`, seen through a `*Count`.
/// @return Its source.
std::string counter_program(const std::string& body) {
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

TEST_CASE("build --asan reports the use of region memory that is gone", "[driver][asan]") {
  const std::string read = "    const value = ptr_read![i64](last);\n";
  const std::string drop = "    slang_rt_region_drop(r);\n";
  for (const OptLevel level : {OptLevel::O0, OptLevel::O3}) {
    const auto good = run_checked(region_program(read + drop), Sanitizer::Address, level);
    INFO(good.err);
    CHECK(good.succeeded());
    CHECK(good.out == "42\n");

    for (const std::string end : {"    slang_rt_region_free(r, block, size);\n",
                                  "    slang_rt_region_reset(r);\n", drop.c_str()}) {
      const auto bad = run_checked(region_program(end + read), Sanitizer::Address, level);
      INFO(end << bad.err);
      CHECK_FALSE(bad.succeeded());
      CHECK(bad.err.contains("heap-use-after-free"));
      CHECK(bad.err.contains("main.sl:"));
    }
  }
}

TEST_CASE("Values without a size are no mistake for a sanitizer", "[driver][asan][race]") {
  const std::string program = R"(
import std.collections;
fun nothing() { yield; }
fun same(value: ()) -> () { return value; }
fun main() {
    var tasks = collections.Vec![Task![()]]();
    for _ <- 0..3 { tasks.push(cor nothing()); }
    var all = Task.all(move tasks);
    all.push(());
    const first = all[0];
    same(first);
    println(all.len());
}
)";
  for (const Sanitizer sanitizer : {Sanitizer::Address, Sanitizer::Thread}) {
    const auto result = run_checked(program, sanitizer, OptLevel::O0);
    INFO(result.err);
    CHECK(result.status == 0);
    CHECK(result.out == "4\n");
  }
}

TEST_CASE("build --race reports a data race, and no race in a program with a lock",
          "[driver][race][timing]") {
  const std::string add = "        ptr_write![i64](at, ptr_read![i64](at) + 1);\n";
  for (const OptLevel level : {OptLevel::O0, OptLevel::O3}) {
    const auto good =
        run_checked(counter_program("        const guard = self.lock.lock();\n" + add),
                    Sanitizer::Thread, level);
    INFO(good.err);
    CHECK(good.succeeded());
    CHECK(good.out == "2002\n");

    const auto bad = run_checked(counter_program(add), Sanitizer::Thread, level);
    INFO(bad.err);
    CHECK_FALSE(bad.succeeded());
    CHECK(bad.err.contains("ThreadSanitizer: data race"));
    CHECK(bad.err.contains("main.sl:"));
  }
}

TEST_CASE("build --race sees a race between coroutines that only the scheduler puts in order",
          "[driver][race][timing]") {
  // One changes the number. A tenth of a second later the other one does. Between that, both start
  // a task, which takes them through the same locks of the scheduler. Nothing in the program says
  // that one change comes after the other, so it is a race, although it never goes wrong.
  //
  // What would hide it from ThreadSanitizer:
  // - Both on one thread. They wait for each other in a function that they only call, which does
  //   not yield, and the second one never stops before its change.
  // - A task that is over when the second one lets go of it, and that ran on the thread of the
  //   first one. So these tasks take a while.
  // - A loop after the first change, which fills the history of the thread.
  const std::string source = R"(
import std.sync;
struct Count {
    at: i64;
    lock: sync.Mutex![i64]; // so that `at` is read again although `count` is constant
    pub fun new() -> Count { return Count.{ at: 0, lock: sync.Mutex(0) }; }
    @[unsafe]
    fun add(self: *Self) {
        const at = self.at.& as RawPtr;
        ptr_write![i64](at, ptr_read![i64](at) + 1);
    }
}
extern "C" fun usleep(microseconds: u32) -> i32;
@[unsafe]
fun pause(microseconds: u32) { _ = usleep(microseconds); }
fun meet(arrived: *sync.Atomic![i64]) {
    _ = arrived.fetch_add(1);
    for arrived.load() < 2 { }
}
fun first(count: *Count, arrived: *sync.Atomic![i64]) {
    meet(arrived);
    count.add();
    cor pause(300000);
}
fun second(count: *Count, arrived: *sync.Atomic![i64]) {
    meet(arrived);
    pause(100000);
    cor pause(300000);
    count.add();
}
)";
  const std::string main_function = R"(
fun main() {
    const count = Count();
    const arrived = sync.Atomic![i64]();
    const a = cor first(count.&, arrived.&);
    const b = cor second(count.&, arrived.&);
    wait a; wait b;
    println(count.at);
}
)";
  for (const OptLevel level : {OptLevel::O0, OptLevel::O3}) {
    const auto bad = run_checked(source + main_function, Sanitizer::Thread, level);
    INFO(bad.err);
    CHECK_FALSE(bad.succeeded());
    CHECK(bad.err.contains("ThreadSanitizer: data race"));
    CHECK(bad.err.contains("main.sl:"));
  }
}

TEST_CASE("build --race tells coroutines apart that take turns on one thread",
          "[driver][race][timing]") {
  // More at a time than can be told apart, and each gets memory that others have had before.
  const auto program = [](const std::string& body) {
    return R"(
import std.collections;
struct Count { at: i64; }
@[unsafe]
fun add(at: RawPtr) { ptr_write![i64](at, ptr_read![i64](at) + 1); }
fun deep(n: i64) -> i64 {
    var room = [n, n, n, n, n, n, n, n];
    if n > 0 { room[(n % 8) as usize] = deep(n - 1); }
    return room[0] + room[7];
}
@[unsafe]
fun work(at: RawPtr, begin: Chan![i64]) {
    _ = <-begin;
    add(at);
    _ = deep(20);
    yield;
}
@[unsafe]
fun main() {
    var counts = collections.Vec![Count]();
    for _ <- 0..1500 { counts.push(Count.{ at: 0 }); }
    for _ <- 0..3 {
        const begin = Chan![i64](cap: 1500);
        var tasks = collections.Vec![Task![()]]();
        for i <- 0..1500 { tasks.push(cor work()" +
           body + R"(, begin.dup())); }
        for i <- 0..1500 { begin <- i; }
        _ = Task.all(move tasks);
    }
    println("end");
}
)";
  };
  const std::vector<std::string> one_worker{"SLANG_WORKERS=1"};
  const auto own = run_checked(program("counts[i as usize].& as RawPtr"), Sanitizer::Thread,
                               OptLevel::O0, one_worker);
  INFO(own.err);
  CHECK(own.succeeded());
  CHECK(own.out == "end\n");
  const auto shared =
      run_checked(program("counts[0].& as RawPtr"), Sanitizer::Thread, OptLevel::O3, one_worker);
  INFO(shared.err);
  CHECK_FALSE(shared.succeeded());
  CHECK(shared.err.contains("ThreadSanitizer: data race"));
  CHECK(shared.err.contains("main.sl:"));
}

TEST_CASE("build --race knows every way in which coroutines hand on", "[driver][race][timing]") {
  // The same number again, changed by one after the other in an order that is real.
  const std::string source = R"(
import std.io;
import std.sync;
import std.time;
struct Count {
    at: i64;
    lock: sync.Mutex![i64]; // so that `at` is read again although `count` is constant
    pub fun new() -> Count { return Count.{ at: 0, lock: sync.Mutex(0) }; }
    @[unsafe]
    fun add(self: *Self) {
        const at = self.at.& as RawPtr;
        ptr_write![i64](at, ptr_read![i64](at) + 1);
    }
}
fun add(count: *Count) { count.add(); }
fun add_often(count: *Count) {
    for _ <- 0..50 { count.add(); yield; time.sleep(time.micros(50)); }
}
fun add_and_send(count: *Count, to: Chan![i64]) { count.add(); to <- 1; }
fun add_and_release(count: *Count, s: *sync.Semaphore) { count.add(); s.release(); }
fun add_and_finish(count: *Count, wg: *sync.WaitGroup) { count.add(); wg.done(); }
fun add_locked(count: *Count, m: *sync.Mutex![i64]) {
    for _ <- 0..200 { const _guard = m.lock(); count.add(); }
}
struct Adder { count: *Count; fun drop(self: *mut Self) { self.count.add(); } }
fun add_when_cancelled(count: *Count, has_begun: Chan![i64]) {
    const _adder = Adder.{ count: count };
    has_begun <- 1;
    for { yield; }
}
fun main() {
    const count = Count();
    for _ <- 0..20 {
        count.add();
        wait cor add(count.&);
        wait cor add_often(count.&);
        const ch = Chan![i64]();
        const sending = cor add_and_send(count.&, ch.dup());
        _ = <-ch;
        count.add();
        wait sending;
        const s = sync.Semaphore(0);
        const releasing = cor add_and_release(count.&, s.&);
        s.acquire();
        count.add();
        wait releasing;
        const wg = sync.WaitGroup();
        wg.add(1);
        const finishing = cor add_and_finish(count.&, wg.&);
        wg.wait();
        count.add();
        wait finishing;
        const m = sync.Mutex(0);
        const one = cor add_locked(count.&, m.&);
        const two = cor add_locked(count.&, m.&);
        wait one; wait two;
        const begun = Chan![i64](cap: 1);
        const cancelled = cor add_when_cancelled(count.&, begun.dup());
        _ = <-begun;
        cancelled.cancel();
        count.add();
    }
    println(count.at);
}
)";
  for (const OptLevel level : {OptLevel::O0, OptLevel::O3}) {
    const auto good = run_checked(source, Sanitizer::Thread, level);
    INFO(good.err);
    CHECK(good.succeeded());
    CHECK(good.out == "9200\n");
  }
}

TEST_CASE("build --race still sees a race between users of different locks",
          "[driver][race][timing]") {
  const std::string body = "        const own = sync.Mutex(0);\n"
                           "        const guard = own.lock();\n"
                           "        ptr_write![i64](at, ptr_read![i64](at) + 1);\n";
  const auto bad = run_checked(counter_program(body), Sanitizer::Thread, OptLevel::O0);
  INFO(bad.err);
  CHECK_FALSE(bad.succeeded());
  CHECK(bad.err.contains("ThreadSanitizer: data race"));
}

TEST_CASE("build --race reports locks taken in different orders", "[driver][race][timing]") {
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
    wait cor both()" +
           second + R"();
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
