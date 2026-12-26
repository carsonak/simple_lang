/// @file
/// @brief What programs print, and when it arrives.

#include "std_program.hpp"

#include "slang/support/format.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

TEST_CASE("Printed text comes before what follows it on stderr", "[driver][output]") {
  // All of it goes to one file, as in the log of a server.
  CHECK(run_std_program("slang_output_order", R"SL(fun main() {
    println("one");
    eprintln("two");
    print("three ");
    panic("four");
})SL",
                        "(./program > log 2>&1; "
                        "printf 'one\\ntwo\\nthree panic[RT0014]: four' | "
                        "cmp -n 33 - log)") == 0);
  CHECK(run_std_program("slang_output_overflow", R"SL(
fun deep(n: i64) -> i64 { if n < 0 { return 0; } return 1 + deep(n + 1) * 2; }
fun main() {
    println("before");
    println(f"{deep(1)}");
})SL",
                        "(./program > out 2> /dev/null; "
                        "echo before | cmp - out)") == 0);
  CHECK(run_std_program("slang_output_io", R"SL(import std.io;
fun main() {
    print("a");
    _ = io.stdout().write_str("b");
    print("c");
})SL",
                        "(./program > out; printf abc | cmp - out)") == 0);
}

TEST_CASE("Much text arrives whole", "[driver][output]") {
  CHECK(run_std_program("slang_output_much", R"SL(fun main() {
    for i <- 0..100000 { println(f"line {i}"); }
    var long = String();
    for _ <- 0..100000 { long.push_str("ab"); }
    print(long);
})SL",
                        "(./program > out; "
                        "test \"$(grep -c '^line' out)\" = 100000 && "
                        "tail -n 2 out | head -n 1 | grep -qx 'line 99999' && "
                        "test \"$(tail -n 1 out | wc -c)\" = 200000)") == 0);
}

TEST_CASE("A question is seen before its answer is read", "[driver][output]") {
  // The answer comes once the question has arrived, or after two seconds.
  CHECK(run_std_program("slang_output_question", R"SL(import std.io;
fun main() -> i32 {
    print("name? ");
    var buf = [0 as u8; 8];
    _ = io.stdin().read(buf[..]);
    return if buf[0] == 'y' as u8 { yield 0; } else { yield 1; };
})SL",
                        "(touch out; (for i in $(seq 1000); do "
                        "if [ -s out ]; then echo y; exit; fi; sleep 0.01; "
                        "done; echo n) | ./program > out)") == 0);
}

TEST_CASE("Text that cannot be written stops the program", "[driver][output]") {
  const std::string lines = "fun main() { for _ <- 0..100000 { println(\"some text\"); } }";
  CHECK(run_std_program("slang_output_full", lines,
                        "(./program > /dev/full 2> err; "
                        "grep -q 'RT0018.*No space' err)") == 0);
  // A reader that has enough is no error.
  CHECK(run_std_program("slang_output_pipe", lines,
                        "(./program 2> err | head -n 1 > out; "
                        "test ! -s err && grep -q some out)") == 0);
  CHECK(run_std_program("slang_output_ignored", lines,
                        "(trap '' PIPE; ./program 2> err | head -n 1 > out; "
                        "test ! -s err && grep -q some out)") == 0);
}

TEST_CASE("A text that is left unfinished gives its memory back", "[driver][output]") {
  CHECK(run_std_program("slang_output_left", R"SL(
fun no(_n: i64) -> Option![i64] { return Option![i64].None; }
fun make() -> Option![String] {
    return Option![String].Some(f"a long text that needs memory {no(1)?}");
}
fun show() -> Option![()] {
    println(f"another long text that needs memory {1}", f"{no(2)?}");
    return Option![()].Some(());
}
struct Wide { n: i64; fun fmt(self: *Self, buf: *mut FmtBuf) {
    println("printed while printing");
    buf.write_str(f"{self.n:>40}" as str);
} }
fun main() -> i32 {
    if make().is_some() or show().is_some() { return 1; }
    println(f"{Wide.{ n: 1 }}", Wide.{ n: 2 });
    return 0;
})SL",
                        "./program > /dev/null") == 0);
}

TEST_CASE("A trap names the line of the statement that failed", "[driver][output]") {
  // `+=` checks the result itself, outside any expression; the line is the statement's, not the
  // start of the file.
  CHECK(run_std_program("slang_trap_line", R"SL(fun main() {
    var x: u8 = 255;
    x += 1;
    println(x);
})SL",
                        "(./program 2> err; grep -q 'main.sl:3:' err || "
                        "{ cat err; exit 1; })") == 0);
}

TEST_CASE("A value shown as code makes the same value again", "[driver][output]") {
  const std::string head = R"SL(import std.collections;
import std.core;
import std.sync;
import std.time;
enum Place![T] { Here(T), Away, }
struct Point { x: i64; at: Place![i64]; name: String; }
fun main() {
)SL";
  const std::vector<std::string> values{
      "collections.Vec![i64]()",
      "collections.Vec.from([1 as u8, 200])",
      R"SL(collections.Vec.from([collections.Vec.from(["a\n", "\""]), collections.Vec![str]()]))SL",
      R"SL(collections.Vec.from([String("own")]))SL",
      R"SL(collections.List.from([1, "a", 'b', 2.5, true]))SL",
      R"SL(collections.ByteBuf.from(b"hi"))SL",
      "collections.ByteBuf()",
      "collections.Deque.from([1.0, 0.1])",
      "collections.BinaryHeap.from([1, 5, 3])",
      R"SL(collections.HashMap.from([(String("k"), collections.Vec.from([1]))]))SL",
      "collections.HashMap![i64, bool]()",
      "collections.HashSet.from(['x'])",
      R"SL(Point.{ x: 1, at: Place![i64].Here(2), name: String("n") })SL",
      "Place![f32].Away",
      R"SL(Option![(i64, str)].Some((1, "t")))SL",
      "core.Rc(core.Owned(5))",
      "sync.Arc(sync.Atomic![u32](initial: 7))",
      "core.RefCell(core.Cell('c'))",
      "[time.millis(5), time.nanos(-1)]",
  };
  const auto program = [&](const std::vector<std::string>& expressions) {
    std::string out = head;
    for (std::size_t i = 0; i < expressions.size(); ++i) {
      const std::string name = "v" + std::to_string(i);
      out += slang::support::format("    const {0} = {1};\n    println(f\"{{{0}:r}}\");\n", name,
                                    expressions[i]);
    }
    return out + "}\n";
  };
  const auto lines_of = [&](const std::string& name, const std::vector<std::string>& expressions) {
    const auto path = std::filesystem::temp_directory_path() / (name + ".txt");
    INFO(program(expressions));
    CHECK(run_std_program(name, program(expressions), "./program > " + path.string()) == 0);
    std::ifstream in(path);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);)
      lines.push_back(line);
    in.close();
    std::filesystem::remove(path);
    return lines;
  };
  const auto code = lines_of("slang_output_code", values);
  REQUIRE(code.size() == values.size());
  CHECK(lines_of("slang_output_code_again", code) == code);
}
