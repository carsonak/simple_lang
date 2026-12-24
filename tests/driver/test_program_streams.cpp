/// @file
/// @brief Programs whose standard streams are closed, not read, or not written, and programs that
///        come to a limit of the system.

#include "std_program.hpp"

#include "slang/support/compiler.h"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("Messages do not go into a program's own files", "[driver][streams]") {
  // Without stdout, the file would get its number.
  CHECK(run_std_program("slang_streams_closed", R"SL(import std.fs;
import std.io;
fun main() -> Result![(), io.IoError] {
    var file = fs.File.create("data")?;
    println("for the user");
    eprintln("for the user");
    file.write_str("data")?;
    return Result.Ok(());
})SL",
                        "(./program >&- && printf data | cmp - data && "
                        "./program 2>&- > /dev/null && printf data | cmp - data && "
                        "./program <&- >&- 2>&- && printf data | cmp - data)") == 0);
}

TEST_CASE("A program ends although nobody reads what it prints", "[driver][streams][timing]") {
  // The reader opens the pipe and sleeps. When the program hangs, it is ended by the reader's end.
  const std::string reader = "(mkfifo pipe; sleep 20 < pipe & reader=$!; "
                             "SLANG_EXIT_TIMEOUT_MS=100 ./program > pipe 2> err; status=$?; "
                             "kill $reader; test $status = 3 && grep -q 'nobody reads' err)";
  const std::string printer = R"SL(
import std.time;
fun print_on() { for { println("more and more text, until the pipe is full"); } }
)SL";
  CHECK(run_std_program("slang_streams_unread", printer + R"SL(fun main() -> i32 {
    cor print_on();
    time.sleep(time.millis(200));
    return 3;
})SL",
                        reader) == 0);
  CHECK(run_std_program("slang_streams_unread_exit",
                        "import std.process;" + printer + R"SL(fun main() {
    cor print_on();
    time.sleep(time.millis(200));
    process.exit(3);
})SL",
                        reader) == 0);
}

TEST_CASE("Writing with std.io to a pipe that nobody reads is an error", "[driver][streams]") {
  CHECK(run_std_program("slang_streams_broken", R"SL(import std.io;
fun main() -> i32 {
    for {
        match io.stdout().write_str("some text\n") {
            Ok(_) => {},
            Err(_) => { return 3; },
        }
    }
})SL",
                        "(mkfifo pipe; true < pipe & "
                        "./program > pipe; test $? = 3)") == 0);
}

TEST_CASE("Waiting for input can be given up", "[driver][streams][timing]") {
  CHECK(run_std_program("slang_streams_input", R"SL(import std.io;
import std.time;
fun read_line() -> usize {
    var buf = [0 as u8; 8];
    return match io.stdin().read(buf[..]) { Ok(n) => n, Err(_) => 100 };
}
fun main() -> i32 {
    const first = wait cor read_line();
    const late = cor read_line();
    time.sleep(time.millis(50));
    late.cancel();
    return first as i32;
})SL",
                        "(mkfifo pipe; (printf abc; exec sleep 20) > pipe & writer=$!; "
                        "SLANG_EXIT_TIMEOUT_MS=-1 timeout 10 ./program < pipe; status=$?; "
                        "kill $writer; test $status = 3)") == 0);
}

TEST_CASE("A program is reported as started only when it is", "[driver][streams]") {
  // With few descriptors, some starts fail. None of those may have run.
  CHECK(run_std_program("slang_streams_descriptors", R"SL(import std.collections;
import std.process;
fun main() {
    var children = collections.Vec![process.Child]();
    for _ <- 0..40 {
        match process.start(["sh", "-c", "echo ran >> ran"]) {
            Ok(child) => children.push(move child),
            Err(_) => {},
        }
    }
    println(children.len());
    for {
        match children.pop() { Some(child) => { var c = move child; _ = c.wait(); } None => { break; } }
    }
})SL",
                        "(ulimit -n 21; ./program > out && test -s ran && "
                        "test $(cat out) -lt 40 && test $(cat out) = $(grep -c ran ran))") == 0);
}

TEST_CASE("Computing tasks do not use up the threads of a program", "[driver][streams][timing]") {
  CHECK(run_std_program("slang_streams_threads", R"SL(import std.collections;
import std.time;
fun count_until(end: time.Instant) -> i64 {
    var n = 0;
    for time.Instant.now() < end { n += 1; }
    return n;
}
fun compute() -> i64 { return count_until(time.Instant.now().add(time.millis(60))); }
fun main() {
    var tasks = collections.Vec![Task![i64]]();
    for _ <- 0..12 { tasks.push(cor compute()); }
    _ = Task.all(move tasks);
})SL",
                        "(SLANG_WORKERS=2 SLANG_MAX_THREADS=3 ./program)") == 0);
}

#if !SLANG_HAS_ASAN // it needs terabytes of addresses, and has a message of its own
TEST_CASE("A bigint that finds no memory stops the program with its code", "[driver][streams]") {
  // Each number takes 128 MiB.
  CHECK(run_std_program("slang_streams_memory", R"SL(import std.collections;
fun main() {
    var numbers = collections.Vec![bigint]();
    for _ <- 0..20 { numbers.push((1 as bigint) << (1 << 30) as bigint); }
    println(numbers.len());
})SL",
                        "(ulimit -v 1500000; ./program 2> err; grep -q RT0003 err)") == 0);
}
#endif
