/// @file
/// @brief The REPL, output of `--emit`, and the exit status of programs.

#include "../support/temp_dir.hpp"
#include "parsed_options.hpp"
#include "std_program.hpp"

#include "slang/diag/codes.hpp"
#include "slang/driver/driver.hpp"
#include "slang/driver/repl.hpp"
#include "slang/support/logger.hpp"

#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <ranges>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace slang::driver;
using namespace slang::support;
using slang::driver_tests::parse;

namespace {

/// @brief What a run of the driver left behind.
struct Outcome {
  int status = 0;  ///< Exit status.
  std::string out; ///< Standard output.
  std::string err; ///< Standard error.
};

/// @brief Runs a command on a program given as text.
/// @param command Command to run.
/// @param src The program, read as standard input.
/// @param emit What `build` makes.
/// @return Exit status and output.
Outcome run_command(Command command, const std::string& src, Emit emit = Emit::Exe) {
  DriverOptions opts;
  opts.command = command;
  opts.allow_unused = true; // Not what these tests are about.
  opts.emit = emit;
  opts.input_files = {"-"};
  Driver driver(opts);
  std::istringstream in(src);
  std::ostringstream out;
  std::ostringstream err;
  const int status = driver.run(in, out, err);
  return {.status = status, .out = out.str(), .err = err.str()};
}

} // namespace

TEST_CASE("build --emit=tokens prints tokens, or errors with a caret", "[driver]") {
  {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.emit = Emit::Tokens;
    opts.input_files = {"-"};
    opts.log_level = LogLevel::Debug;
    opts.log_categories = LogCategory::Lexer | LogCategory::Driver;
    Driver driver(opts);

    std::istringstream in("fun main() { return 0z10; }");
    std::ostringstream out;
    std::ostringstream err;
    std::ostringstream logs;

    CHECK(driver.run(in, out, err, &logs) == 0);
    CHECK(err.str().empty());
    CHECK(out.str().contains("KW_FUN"));
    CHECK(out.str().contains("NUM = 0z10"));
    CHECK(logs.str().contains("[debug][driver] begin driver_run"));
  }

  const Outcome bad = run_command(Command::Build, "const bad = \"unclosed;", Emit::Tokens);
  CHECK(bad.status == 1);
  CHECK(bad.out.empty());
  CHECK(bad.err.contains("error[L0004]"));
  CHECK(bad.err.contains("^~~~~~~~~"));
}

TEST_CASE("check reports errors and prints nothing else", "[driver]") {
  const Outcome good = run_command(Command::Check, "pub fun f() -> i64 { return 1; }");
  CHECK(good.status == 0);
  CHECK(good.out.empty());
  CHECK(good.err.empty());

  const Outcome bad = run_command(Command::Check, "fun f() -> i64 { return nope; }");
  CHECK(bad.status == 1);
  CHECK(bad.out.empty());
  CHECK(bad.err.contains("error[S0"));
  CHECK(bad.err.contains("'slangc explain S0"));

  const Outcome syntax = run_command(Command::Check, "fun f( {");
  CHECK(syntax.status == 1);
  CHECK_FALSE(syntax.err.contains("slangc explain"));
}

TEST_CASE("A directory left alone is an error, not a crash", "[driver]") {
  DriverOptions opts;
  opts.command = Command::Check;
  opts.alone = true; // Otherwise its programs are checked.
  opts.input_files = {std::filesystem::temp_directory_path().string()};
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  CHECK(driver.run(in, out, err) == 1);
  CHECK(err.str().contains("is a directory"));
}

TEST_CASE("A build never replaces its own sources", "[driver]") {
  const std::filesystem::path dir =
      slang::test_support::unique_temp_dir("slang_output_over_source");
  std::filesystem::create_directories(dir / "helper");
  const auto read = [](const std::string& path) {
    std::ifstream file(path);
    return std::string(std::istreambuf_iterator<char>(file), {});
  };
  const auto write = [&](const char* name, const std::string& text) {
    std::ofstream(dir / name) << text;
    return (dir / name).string();
  };
  const std::string helper_text = "pub fun one() -> i64 { return 1; }\n";
  const std::string main_text = "import helper;\nfun main() { println(helper.one()); }\n";
  write("slang.toml", "[package]\nname = \"demo\"\n");
  const std::string helper = write("helper/helper.sl", helper_text);
  const std::string main = write("main.sl", main_text);
  for (const std::string& output : {main, helper}) {
    for (const Emit emit : {Emit::Exe, Emit::Obj, Emit::Ir, Emit::Ast, Emit::Tokens}) {
      // The syntax alone names no imported file.
      if (output == helper && (emit == Emit::Ast || emit == Emit::Tokens))
        continue;
      DriverOptions opts;
      opts.command = Command::Build;
      opts.emit = emit;
      opts.input_files = {main};
      opts.output_path = output;
      std::istringstream in;
      std::ostringstream out;
      std::ostringstream err;
      CHECK(Driver(opts).run(in, out, err) == 1);
      CHECK(err.str().contains("is a source file"));
      CHECK(read(main) == main_text);
      CHECK(read(helper) == helper_text);
    }
  }
  std::filesystem::remove_all(dir);
}

TEST_CASE("explain prints the page of a code", "[driver][diag]") {
  const auto explain = [](std::vector<std::string> codes) {
    DriverOptions opts;
    opts.command = Command::Explain;
    opts.input_files = std::move(codes);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const int status = Driver(opts).run(in, out, err);
    return Outcome{.status = status, .out = out.str(), .err = err.str()};
  };
  const Outcome one = explain({"s0041"});
  CHECK(one.status == 0);
  CHECK(one.out.starts_with("S0041: "));
  CHECK(one.out.contains(":\n\n    fun "));
  CHECK(one.out.contains("\nFix\n"));
  CHECK_FALSE(one.out.contains("```"));
  CHECK(one.out.contains("\nCause\n"));
  CHECK(one.out.ends_with("\nRule: ref.outlive (control_flow_and_ownership.md)\n"));

  const Outcome mixed = explain({"S9999", "RT0010"});
  CHECK(mixed.status == 1);
  CHECK(mixed.err.contains("S9999"));
  CHECK(mixed.out.contains("Output:\n\n    3\n"));

  for (const auto& code : slang::diag::all_codes()) {
    INFO(code.name);
    CHECK(slang::diag::error_page(code.code).starts_with("# "));
  }
}

TEST_CASE("build --emit prints the syntax tree, the HIR, or the IR", "[driver]") {
  const std::string src = "fun add(a: i64, b: i64) -> i64 { return a + b; }\n"
                          "fun main() { println(add(1, 2)); }";
  const auto dump = [&src](Emit emit) {
    const Outcome res = run_command(Command::Build, src, emit);
    CHECK(res.status == 0);
    CHECK(res.err == "");
    return res.out;
  };
  CHECK(dump(Emit::Ast).contains("(fun add"));
  const std::string hir = dump(Emit::Hir);
  CHECK(hir.contains("hir module <stdin>"));
  CHECK(hir.contains("fun add("));
  CHECK(dump(Emit::Ir).contains("define"));
}

TEST_CASE("build --emit with -o - prints to standard output", "[driver]") {
  // `-` is standard output, as for an input; no file of that name is made.
  DriverOptions opts;
  opts.command = Command::Build;
  opts.allow_unused = true;
  opts.emit = Emit::Ir;
  opts.output_path = "-";
  opts.input_files = {"-"};
  std::istringstream in("fun main() { println(1); }");
  std::ostringstream out;
  std::ostringstream err;
  CHECK(Driver(opts).run(in, out, err) == 0);
  CHECK(out.str().contains("define"));
  CHECK_FALSE(std::filesystem::exists("-"));
}

TEST_CASE("build --emit=layout shows sizes, unused bytes and stack frames", "[driver]") {
  const Outcome res = run_command(Command::Build,
                                  "struct Mixed { flag: bool; count: i64; }\n"
                                  "pub struct Tight { count: i64; }\n"
                                  "fun main() { const m = Mixed.{ flag: true, "
                                  "count: 2 }; println(f\"{m.count}\"); }\n",
                                  Emit::Layout);
  CHECK(res.status == 0);
  CHECK(res.err == "");
  CHECK(res.out.contains("struct Mixed: size 16, align 8, 7 unused\n"));
  CHECK(res.out.contains("     1  7 unused\n"));
  CHECK(res.out.contains("     8  count: i64 (8 bytes)\n"));
  CHECK(res.out.contains("fun main: frame "));
  // What the standard library declares stays out of the way.
  CHECK_FALSE(res.out.contains("std."));
}

TEST_CASE(
    "ReplSession evaluates expressions, persists vars/structs/funcs, and handles meta-commands",
    "[driver][repl]") {
  using slang::driver::ReplSession;

  ReplSession repl;
  std::ostringstream out;
  std::ostringstream err;

  REQUIRE(repl.eval_line("1 + 2 * 3", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str().contains("7 : i64"));

  out.str("");
  REQUIRE(repl.eval_line("var x = 10;", out, err) == 0);
  REQUIRE(repl.eval_line("x = x + 5;", out, err) == 0);
  REQUIRE(repl.eval_line("x", out, err) == 0);
  CHECK(err.str().empty());
  CHECK(out.str().contains("15 : i64"));

  out.str("");
  const std::string struct_def = "struct Point { x: i64; y: i64; }";
  CHECK(ReplSession::is_input_complete(struct_def));
  CHECK_FALSE(ReplSession::is_input_complete("struct Point { x: i64;"));
  REQUIRE(repl.eval_line(struct_def, out, err) == 0);
  REQUIRE(repl.eval_line("Point.{ x: 3, y: 4 }", out, err) == 0);
  CHECK(out.str().contains("Point.{ x: 3, y: 4 } : Point"));

  out.str("");
  REQUIRE(repl.eval_line(":type Point.{ x: 1, y: 2 }", out, err) == 0);
  CHECK(out.str().contains("Point"));

  out.str("");
  REQUIRE(repl.eval_line(":ir 1 + 2", out, err) == 0);
  CHECK(out.str().contains("define"));

  out.str("");
  REQUIRE(repl.eval_line("import std.collections;", out, err) == 0);
  REQUIRE(repl.eval_line("collections.Vec![i64]().len()", out, err) == 0);
  CHECK(out.str() == "0 : usize\n");
  CHECK(repl.eval_line("import std.no_such_module;", out, err) == 1);
  CHECK(err.str().contains("M0001"));

  out.str("");
  REQUIRE(repl.eval_line(":reset", out, err) == 0);
  CHECK(out.str().contains("session reset"));

  CHECK(repl.eval_line(":quit", out, err) == -1);
}

TEST_CASE("The result of main becomes the exit status", "[driver][codegen]") {
  const std::string err_main = R"SL(import std.core;
import std.io;
fun main() -> core.Result![(), io.IoError] { return core.Result.Err(io.IoError.NotFound); }
)SL";
  CHECK(run_std_program("slang_main_err_test", err_main) == 1);
  CHECK(run_std_program("slang_main_ok_test", R"SL(import std.core;
fun main() -> core.Result![(), str] { return core.Result.Ok(()); }
)SL") == 0);
  CHECK(run_std_program("slang_main_void_test", "fun main() { }") == 0);
  CHECK(run_std_program("slang_main_i32_test", "fun main() -> i32 { return 7; }") == 7);

  const auto run = [](const std::string& src) {
    const Outcome res = run_command(Command::Run, src);
    CHECK(res.out == "");
    return std::format("{} {}", res.status, res.err.substr(0, res.err.find(']')));
  };
  CHECK(run("fun main() -> i32 { return -3; }") == "-3 ");
  CHECK(run("fun main() { }") == "0 ");
  CHECK(run("fun main() -> str { return \"a\"; }") == "1 error[S0036");
  CHECK(run("fun main(a: i64) -> i64 { return a; }") == "1 error[S0036");
  CHECK(run("fun f() { }") == "1 error[S0036");
}

TEST_CASE("Warnings concern only the code that the author wrote", "[driver][module][warnings]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_warnings_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "app/util", ec);
  fs::create_directories(tmp / ".slang/vendor/extpkg/src", ec);
  const auto write = [&tmp](const fs::path& path, std::string_view text) {
    std::ofstream(tmp / path) << text;
  };
  write("slang.toml", "[package]\nname = \"demo\"\nentry = \"app\"\n\n"
                      "[dependencies]\nextpkg = \"0.1.0\"\n");
  write("slang.lock", "version = 1\n\n[[package]]\nname = \"extpkg\"\n"
                      "version = \"0.1.0\"\nroot = \".slang/vendor/extpkg/src\"\n"
                      "deps = []\n");
  write(".slang/vendor/extpkg/src/ext.sl",
        "pub fun bonus() -> i64 { const unused = 1; return 100; }\n");
  write("app/util/util.sl", "pub fun two() -> i64 { const unused = 2; return 2; }\n");
  write("main.sl", "import app.util;\nimport extpkg;\n"
                   "fun main() -> i64 { return util.two() + extpkg.bonus(); }\n");

  const auto check = [&tmp](bool deny) {
    DriverOptions opts;
    opts.command = Command::Check;
    opts.error_format = slang::diag::ErrorFormat::Short;
    opts.deny_warnings = deny;
    opts.input_files = {(tmp / "main.sl").string()};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const int status = Driver(opts).run(in, out, err);
    return std::pair{status, err.str()};
  };
  const auto [status, err] = check(false);
  CHECK(status == 0);
  CHECK(err.contains("util.sl:1:24: warning[W0001]"));
  CHECK(!err.contains("ext.sl"));
  CHECK(check(true).first == 1);
  fs::remove_all(tmp, ec);
}

TEST_CASE("Text that --emit names goes to the file of -o", "[driver][cli]") {
  namespace fs = std::filesystem;
  const fs::path file = slang::test_support::unique_temp_dir("slang_emit_hir") / "hir.txt";
  fs::create_directories(file.parent_path());
  std::error_code ec;
  fs::remove(file, ec);
  DriverOptions opts;
  opts.command = Command::Build;
  opts.allow_unused = true; // Not what this test is about.
  opts.emit = Emit::Hir;
  opts.output_path = file.string();
  opts.input_files = {"-"};
  std::istringstream in("fun add(a: i64) -> i64 { return a; }");
  std::ostringstream out;
  std::ostringstream err;
  CHECK(Driver(opts).run(in, out, err) == 0);
  CHECK(out.str().empty());
  std::ifstream written(file);
  const std::string text((std::istreambuf_iterator<char>(written)),
                         std::istreambuf_iterator<char>());
  CHECK(text.contains("fun add("));
  fs::remove_all(file.parent_path(), ec);
}

TEST_CASE("Text that cannot be written is an error", "[driver][cli]") {
  const auto print_to = [](Emit emit, const std::string& path) {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.emit = emit;
    opts.input_files = {"-"};
    opts.output_path = path;
    std::istringstream in("fun main() { println(1); }");
    std::ostringstream out;
    std::ostringstream err;
    const int status = Driver(opts).run(in, out, err);
    return Outcome{.status = status, .out = out.str(), .err = err.str()};
  };
  for (const Emit emit : {Emit::Tokens, Emit::Ast, Emit::Hir, Emit::Ir, Emit::Layout}) {
    // The first cannot be opened, and the second has no room for a single byte.
    for (const std::string path : {"/nonexistent/text", "/dev/full"}) {
      const Outcome result = print_to(emit, path);
      CHECK(result.status == 1);
      CHECK(result.err.contains(path));
    }
  }
}

TEST_CASE("build stops at names that are never used, unless told to go on", "[driver]") {
  const std::string src = "fun spare() {}\nfun main() { println(1); }\n";
  const auto with = [&src](Command command, bool allow) {
    DriverOptions opts;
    opts.command = command;
    opts.allow_unused = allow;
    opts.emit = command == Command::Build ? Emit::Ir : Emit::Exe;
    opts.input_files = {"-"};
    Driver driver(opts);
    std::istringstream in(src);
    std::ostringstream out;
    std::ostringstream err;
    return std::pair{driver.run(in, out, err), err.str()};
  };
  const auto [built, built_err] = with(Command::Build, false);
  CHECK(built == 1);
  CHECK(built_err.contains("error[W0006]"));
  CHECK(built_err.contains("--allow-unused"));
  const auto [allowed, allowed_err] = with(Command::Build, true);
  CHECK(allowed == 0);
  CHECK(allowed_err.contains("warning[W0006]"));
  const auto [checked, checked_err] = with(Command::Check, false);
  CHECK(checked == 0);
  CHECK(checked_err.contains("warning[W0006]"));
  CHECK(parse({"build", "--allow-unused", "-"})->allow_unused);
  CHECK_FALSE(parse({"run", "--allow-unused", "-"}).has_value());
}

TEST_CASE("in-memory std AST cache reuses unchanged files and invalidates on edit", "[driver]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_std_ast_cache");
  const fs::path core_dir = tmp / "core";
  std::error_code ec;
  fs::create_directories(core_dir, ec);
  const fs::path core_file = core_dir / "core.sl";
  {
    std::ofstream out(core_file);
    out << "pub fun helper() -> i64 { return 1; }\n";
  }
  const auto check_src = [&](const std::string& src) {
    DriverOptions opts;
    opts.command = Command::Check;
    opts.std_path = tmp.string();
    opts.input_files = {"-"};
    std::istringstream in(src);
    std::ostringstream out;
    std::ostringstream err;
    return std::pair{Driver(opts).run(in, out, err), err.str()};
  };
  const std::string prog = "import std.core;\nfun main() { const x = core.helper(); _ = x; }\n";
  CHECK(check_src(prog).first == 0);
  // Second run hits the in-memory cache and gives the same result.
  CHECK(check_src(prog).first == 0);

  // Editing the std file changes its size/mtime and must invalidate the cache.
  {
    std::ofstream out(core_file);
    out << "pub fun helper(a: i64) -> i64 { return a + 1; }\n";
  }
  const auto [status, err] = check_src(prog);
  CHECK(status == 1);
  CHECK(err.contains("S0016"));
  fs::remove_all(tmp, ec);
}

TEST_CASE("slangc --batch and --check-deps match standalone driver output", "[driver]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_batch_test");
  fs::create_directories(tmp / "bad"); // Beside ok.sl, bad.sl would belong to it.
  const fs::path cache_dir = tmp / "cache";
  const fs::path ok_sl = tmp / "ok.sl";
  const fs::path bad_sl = tmp / "bad/bad.sl";
  {
    std::ofstream out(ok_sl);
    out << "fun main() { const x = 1; _ = x; }\n";
  }
  {
    std::ofstream out(bad_sl);
    out << "fun f() -> i64 { return true; }\n";
  }

  const auto make_req = [&](const std::vector<std::string>& args) {
    std::string req = std::format("REQ {} {}\n{}", tmp.string().size(), args.size(), tmp.string());
    for (const auto& a : args)
      req += std::format("{}\n{}", a.size(), a);
    req.push_back('\n');
    return req;
  };

  const std::string batch_input =
      make_req({"slangc", "check", "--cache-dir", cache_dir.string(), ok_sl.string()}) +
      make_req(
          {"slangc", "check", "--check-deps", "--cache-dir", cache_dir.string(), ok_sl.string()}) +
      make_req({"slangc", "check", "--error-format=short", bad_sl.string()});

  auto parsed = parse({"--batch"});
  REQUIRE(parsed.has_value());
  std::istringstream in(batch_input);
  std::ostringstream out;
  std::ostringstream err;
  CHECK(Driver(*parsed).run(in, out, err) == 0);
  INFO("out: " << out.str());
  CHECK(err.str().empty());
  CHECK(out.str().contains("RES 0 0 0\n"));
  CHECK(out.str().contains("RES 1 0 "));
  CHECK(out.str().contains("S0010"));
  std::error_code ec;
  fs::remove_all(tmp, ec);
}

TEST_CASE("Names that the compiler makes never meet those of a program", "[driver][lang]") {
  // Not a language test: names like these get a style warning, which such a test may not have.
  const Outcome o = run_command(Command::Run, R"SL(
    fun same![T](x: T) -> T { return x; }
    fun same__i64(x: str) -> str { return x; }
    struct Box![T] { item: T; }
    struct Box__i64 { item: str; }
    fun main__closure_0(x: i64) -> i64 { return x * 100; }
    fun __slang_align_of() -> usize { return 7; }
    fun __slang_zero() -> i64 { return 7; }
    fun __slang_str_as_bytes(x: i64) -> i64 { return x; }
    fun main() {
        assert(same![i64](1) == 1 and same__i64("text") == "text");
        assert(Box![i64].{ item: 5 }.item == 5 and Box__i64.{ item: "own" }.item == "own");
        const add = fun(x: i64) -> i64 { return x + 1; };
        assert(add(1) == 2 and main__closure_0(1) == 100);
        assert(__slang_align_of() == 7 and __slang_zero() == 7 and __slang_str_as_bytes(3) == 3);
        assert(align_of![i64]() == 8 and "text".len() == 4);
    }
  )SL");
  CHECK(o.status == 0);
  CHECK_FALSE(o.err.contains("error"));
}
