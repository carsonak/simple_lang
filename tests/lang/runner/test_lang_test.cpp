/// @file
/// @brief Tests of the runner itself: what must make a language test fail.

#include "batch_worker.hpp"
#include "lang_test.hpp"
#include "test_dir.hpp"

#include "slang/support/target_features.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;
using namespace slang::lang_test;

TEST_CASE("Accepted programs give no error", "[lang-runner]") {
  const TestDir dir("slang_runner_ok");
  CHECK(dir.run("a.ok.sl", "fun f() -> i64 { return 1; }\n") == "");
  CHECK(dir.run("b.ok.sl", "\nfun f() -> i64 { return nope; }\n").contains("error[S0006]"));
  CHECK(dir.run("c.ok.sl", "fun f() {} //~ S0006\n").starts_with("problem"));
}

TEST_CASE("Accepted programs with a main also have to run", "[lang-runner]") {
  const TestDir dir("slang_runner_ok_runs");
  CHECK(dir.run("a.ok.sl", "fun main() { println(\"not compared\"); }\n") == "");
  CHECK(dir.run("b.ok.sl", "fun unused() {}\nfun main() {}\n") == "");
  const std::string trap = "fun at(v: []i64, i: usize) -> i64 { return v[i]; }\n"
                           "fun main() { const v = [1]; println(at(v[..], 3)); }\n";
  CHECK(dir.run("c.ok.sl", trap).contains("ended with signal 6"));
}

TEST_CASE("Rejected programs give the marked codes on their lines", "[lang-runner]") {
  const TestDir dir("slang_runner_reject");
  CHECK(dir.run("a.reject.sl", "fun f() -> i64 { return nope; } //~ S0006\n") == "");
  CHECK(dir.run("b.reject.sl", "fun f() -> i64 { return nope; }\n\n//~^^ S0006\n") == "");

  const std::string wrong_code =
      dir.run("c.reject.sl", "fun f() -> i64 { return nope; } //~ S0010\n");
  CHECK(wrong_code.contains("missing: c.reject.sl:1: S0010"));
  CHECK(wrong_code.contains("unexpected: "));

  const std::string wrong_line =
      dir.run("d.reject.sl", "//~ S0006\nfun f() -> i64 { return nope; }\n");
  CHECK(wrong_line.contains("missing: d.reject.sl:1: S0006"));
  CHECK(wrong_line.contains(":2:"));

  const std::string extra = dir.run(
      "e.reject.sl", "fun f() -> i64 { return nope; } //~ S0006\nfun g() -> i64 { return no; }\n");
  CHECK(extra.contains("unexpected: "));
  CHECK_FALSE(extra.contains("missing: "));

  const std::string accepted = dir.run("f.reject.sl", "fun f() {} //~ S0006\n");
  CHECK(accepted.contains("missing: "));
  CHECK(accepted.contains("exit status 0, not 1"));
}

TEST_CASE("Running programs print and exit as they should", "[lang-runner]") {
  const TestDir dir("slang_runner_run");
  const std::string hello = "//@ exit: 3\nfun main() -> i64 { println(\"hi\"); return 3; }\n";
  CHECK(dir.run("a.run.sl", "fun main() {}\n") == "");
  CHECK(dir.run("b.run.sl", "fun main() -> i64 { return 3; }\n").contains("exit status 3, not 0"));
  CHECK(dir.run("hello.run.sl", hello).contains("there is no hello.out"));
  CHECK(dir.run("hello.run.sl", hello, true) == "");
  CHECK(read_file(dir.path() / "hello.out") == "hi\n");
  CHECK(dir.run("hello.run.sl", hello) == "");
  dir.write("hello.out", "ho\n");
  CHECK(dir.run("hello.run.sl", hello).contains("line 1 of the output"));
}

TEST_CASE("Programs for another processor are compiled, not run", "[lang-runner]") {
  const TestDir dir("slang_runner_processor");
  const std::string here = slang::support::default_host_target_info().arch;
  const std::string other = here == "x86_64" ? "aarch64" : "x86_64";
  const auto program_for = [](const std::string& processor, std::string_view main) {
    return std::format("//@ processor: {}\n{}\n", processor, main);
  };
  constexpr std::string_view kFails = "fun main() -> i64 { return 3; }";
  CHECK(dir.run("a.run.sl", program_for(here, kFails)).contains("exit status 3, not 0"));
  CHECK(dir.run("b.run.sl", program_for(other, kFails)) == "");
  CHECK(dir.run("c.run.sl", program_for(other, "fun main() { nope(); }")).contains("error[S0006]"));

  // Its marks count as they do here.
  const std::string only_there =
      program_for(other, std::format("@[target_feature(\"{}\")]\n"
                                     "fun f() -> i64 {{ return nope; }} //~ S0006",
                                     other == "aarch64" ? "neon" : "sse2"));
  CHECK(dir.run("d.reject.sl", only_there) == "");
  CHECK(dir.run("e.run.sl", program_for("6502", kFails)).starts_with("problem"));
}

TEST_CASE("Programs that should trap stop with the given code", "[lang-runner]") {
  const TestDir dir("slang_runner_trap");
  const std::string divide =
      "fun main() -> i64 { var zero = 0; zero = zero * 2; return 1 / zero; }\n";
  CHECK(dir.run("a.trap.sl", "//@ trap: RT0001\n" + divide) == "");
  CHECK(dir.run("b.trap.sl", "//@ trap: RT0010\n" + divide).contains("did not trap with RT0010"));
  CHECK(dir.run("c.trap.sl", "//@ trap: RT0001\nfun main() {}\n").contains("not a trap"));
  CHECK(dir.run("d.trap.sl", divide).starts_with("problem"));
}

TEST_CASE("A hang is a failed test", "[lang-runner]") {
  const TestDir dir("slang_runner_hang");
  CHECK(dir.run("a.run.sl", "//@ timeout: 1\nfun main() { for { } }\n")
            .contains("ran for more than 1 s"));
}

TEST_CASE("Tests of generated code go through FileCheck", "[lang-runner]") {
  const TestDir dir("slang_runner_ir");
  const std::string add = "fun add(a: i64, b: i64) -> i64 { return a + b; }\n";
  CHECK(dir.run("a.ir.sl", "// CHECK: define{{.*}} i64 @_.add\n" + add) == "");
  CHECK(dir.run("b.ir.sl", "// CHECK: fmul\n" + add).contains("FileCheck"));
}

TEST_CASE("A directory with a slang.toml is one test", "[lang-runner]") {
  const TestDir dir("slang_runner_project");
  dir.write("p.reject/slang.toml", "[package]\nname = \"p\"\n");
  dir.write("p.reject/main.sl", "import util;\nfun main() {}\n");
  dir.write("p.reject/util/util.sl", "\npub fun f() -> i64 { return no; } //~ S0006\n");
  dir.write("p.ok.sl", "fun main() {}\n");
  const TestList found = find_tests(dir.path());
  CHECK(found.problems.empty());
  REQUIRE(found.tests.size() == 2);
  CHECK(TestDir::run_at(dir.path() / "p.reject") == "");
}

TEST_CASE("Files that are not proper tests are problems", "[lang-runner]") {
  const TestDir dir("slang_runner_problems");
  dir.write("sub/unclear.sl", "fun main() {}\n");
  dir.write("sub/lonely.reject.sl", "fun f() -> i64 { return no; } //~ S0006\n");
  dir.write("sub/unmarked.reject.sl", "fun main() {}\n");
  dir.write("sub/key.ok.sl", "//@ colour: red\nfun main() {}\n");
  dir.write("sub/fine.two.reject.sl", "fun f() -> i64 { return no; } //~ S0006\n");
  dir.write("sub/fine.ok.sl", "fun main() {}\n");
  const TestList found = find_tests(dir.path());
  REQUIRE(found.problems.size() == 4);
  const auto is_reported = [&found](std::string_view file) {
    for (const std::string& problem : found.problems) {
      if (problem.contains(file))
        return true;
    }
    return false;
  };
  CHECK(is_reported("unclear.sl"));
  CHECK(is_reported("lonely.reject.sl"));
  CHECK(is_reported("unmarked.reject.sl"));
  CHECK(is_reported("key.ok.sl"));
  CHECK(find_tests(dir.path() / "missing").problems.size() == 1);
}

TEST_CASE("Examples in documents are tests", "[lang]") {
  const TestDir dir("slang_runner_docs");
  const auto report = [&dir](const std::string& text) {
    const TestList found = find_tests(dir.write("a.md", text));
    std::string out;
    for (const std::string& problem : found.problems)
      out += problem;
    const Tools tools{.slangc = SLANG_TEST_SLANGC, .filecheck = SLANG_TEST_FILECHECK};
    for (const LangTest& test : found.tests) {
      for (const std::string& line : run_test(test, tools))
        out += line + "\n";
    }
    return out;
  };
  const std::string bad = "fun f() -> i64 { return true; }\n```\n";
  CHECK(report("```slang\nfun f() {}\n```\n").empty());
  CHECK(report("```slang\n" + bad).contains("unexpected: "));
  // An example with a `main` runs, and an error may be its point.
  const std::string fails = "fun main() -> i64 { return 3; }\n```\n";
  CHECK(report("```slang exit=3\n" + fails).empty());
  CHECK(report("```slang\n" + fails).contains("exit status 3, not 0"));
  CHECK(report("```slang exit=2\n" + fails).contains("exit status 3, not 2"));
  CHECK(report("```slang exit=x\n" + fails).contains("no exit status"));
  CHECK(report("```slang reject=S0010\n" + bad).empty());
  CHECK(report("```slang reject=S0011\n" + bad).contains("missing: "));
  // A warning is expected as an error is, and fails a plain example.
  const std::string unused = "fun main() { const x = 1; }\n```\n";
  CHECK(report("```slang reject=W0001\n" + unused).empty());
  CHECK(report("```slang\n" + unused).contains("unexpected: "));
  CHECK(report("```slang ignore=needs a network\n" + bad).empty());
  CHECK(report("```sh\n" + bad).empty());
  CHECK(report("```slang wrong\n" + bad).contains("unknown mark"));
  CHECK(report("```\n" + bad).contains("without a language"));
  CHECK(report("```slang test\n@[test] fun f() { assert(true); }\n```\n").empty());
  CHECK(report("```slang test\n@[test] fun f() { assert(false); }\n```\n").contains("1 failed"));

  const std::string print = "```slang run\nfun main() { println(\"1\"); }\n```\n";
  CHECK(report(print + "Prints:\n") == "");
  CHECK(report(print + "\n```text output\n1\n```\n") == "");
  CHECK(report(print + "\n```text output\n2\n```\n").contains("line 1 of the"));
  const std::string file = "```slang file=a/b.sl\npub fun one() -> i64 { return "
                           "1; }\n```\n";
  const std::string uses = "import a;\nfun main() { println(f\"{a.one()}\"); }\n```\n";
  std::string used = file;
  used += "Then:\n```slang run\n";
  used += uses;
  used += "```text output\n1\n```\n";
  CHECK(report(used).empty());
  CHECK(report("```slang reject=M0001\n" + uses).empty());
  CHECK(report(file).contains("no example uses 'a/b.sl'"));
  CHECK(report("```slang trap=RT0001\nfun main() { var z = 0; _ = 1 / z; }\n"
               "```\n")
            .empty());
}

TEST_CASE("A message matches the page's pattern, holes taking any text", "[lang-runner]") {
  using slang::lang_test::message_matches;
  CHECK(message_matches("mismatched types", "mismatched types"));
  CHECK_FALSE(message_matches("mismatched types", "mismatched type"));
  CHECK(message_matches("'{name}' is not declared", "'x' is not declared"));
  CHECK_FALSE(message_matches("'{name}' is not declared", "'' is not declared"));
  CHECK(message_matches("expected {want}, found {got}", "expected i64, found str"));
  CHECK_FALSE(message_matches("expected {want}, found {got}", "expected i64, found "));
  CHECK_FALSE(message_matches("expected {want}, found {got}", "wanted i64, found str"));
  CHECK(message_matches("{what}", "anything at all"));
}

TEST_CASE("The failing example of an error page prints one of its messages", "[lang]") {
  const TestDir dir("slang_runner_messages");
  const auto report = [&dir](const std::string& message) {
    const TestList found =
        find_tests(dir.write("S0010.md", "```text message\n" + message +
                                             "\n```\n\n```slang reject=S0010\n"
                                             "fun f() -> i64 { return true; }\n```\n"));
    const Tools tools{.slangc = SLANG_TEST_SLANGC, .filecheck = SLANG_TEST_FILECHECK};
    std::string out;
    for (const LangTest& test : found.tests)
      for (const std::string& line : run_test(test, tools))
        out += line + "\n";
    return out;
  };
  CHECK(report("{what}").empty());
  CHECK(report("this message is never printed").contains("Message section"));
}

TEST_CASE("BatchWorker compiles multiple requests and recovers from failures", "[lang]") {
  const TestDir dir("slang_batch_worker");
  const fs::path ok_file = dir.write("ok.sl", "fun f() -> i64 { return 1; }\n");
  // Beside ok.sl, it would belong to the same module.
  const fs::path bad_file = dir.write("bad/bad.sl", "fun f() -> i64 { return true; }\n");

  BatchWorker worker(SLANG_TEST_SLANGC);
  const std::vector<std::string> ok_args{SLANG_TEST_SLANGC, "check", ok_file.string()};
  auto r1 = worker.run(ok_args, dir.path(), std::chrono::seconds(10));
  REQUIRE(r1.has_value());
  CHECK(r1->status == 0);

  const std::vector<std::string> bad_args{SLANG_TEST_SLANGC, "check", "--error-format=short",
                                          bad_file.string()};
  auto r2 = worker.run(bad_args, dir.path(), std::chrono::seconds(10));
  REQUIRE(r2.has_value());
  CHECK(r2->status == 1);
  CHECK(r2->err.contains("S0010"));

  // Subsequent valid request on the same worker continues working cleanly.
  const int process = worker.process();
  auto r3 = worker.run(ok_args, dir.path(), std::chrono::seconds(10));
  REQUIRE(r3.has_value());
  CHECK(r3->status == 0);
  CHECK(worker.process() == process);
}

TEST_CASE("A BatchWorker that has grown too large is replaced", "[lang]") {
  const TestDir dir("slang_batch_worker_memory");
  const fs::path file = dir.write("ok.sl", "fun f() -> i64 { return 1; }\n");
  const std::vector<std::string> args{SLANG_TEST_SLANGC, "check", file.string()};

  // Every process is larger than one byte.
  BatchWorker worker(SLANG_TEST_SLANGC, 1);
  REQUIRE(worker.run(args, dir.path(), std::chrono::seconds(10)).has_value());
  const int first = worker.process();
  const auto second = worker.run(args, dir.path(), std::chrono::seconds(10));
  REQUIRE(second.has_value());
  CHECK(second->status == 0);
  CHECK(worker.process() != first);
}
