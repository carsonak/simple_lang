/// @file
/// @brief The command line, the REPL, modules, and compiled programs.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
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

#include "slang/codegen/object_emitter.hpp"
#include "slang/driver/driver.hpp"
#include "slang/driver/repl.hpp"
#include "slang/support/logger.hpp"
#include "slang/support/process.hpp"
#include "std_program.hpp"

using namespace slang::driver;
using namespace slang::support;

namespace {

/// @brief Parses a command line.
/// @param args Arguments after the program name.
/// @return The options, or the error.
std::expected<DriverOptions, std::string>
parse(std::vector<const char*> args)
{
    args.insert(args.begin(), "slangc");
    return parse_cli_args(static_cast<int>(args.size()), args.data());
}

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
Outcome run_command(Command command, const std::string& src,
                    Emit emit = Emit::Exe)
{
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

TEST_CASE("The command line names a command and its files", "[driver]")
{
    const auto dump =
        parse({"build", "--emit=tokens", "--log-level=debug", "--log-filter",
               "lexer,driver", "input.sl"});
    REQUIRE(dump.has_value());
    CHECK(dump->command == Command::Build);
    CHECK(dump->emit == Emit::Tokens);
    CHECK(dump->log_level == LogLevel::Debug);
    CHECK(has_category(dump->log_categories, LogCategory::Lexer));
    CHECK(has_category(dump->log_categories, LogCategory::Driver));
    CHECK_FALSE(has_category(dump->log_categories, LogCategory::Codegen));
    CHECK(dump->input_files == std::vector<std::string>{"input.sl"});

    const auto run = parse({"run", "-O2", "a.sl", "--", "-x", "run"});
    REQUIRE(run.has_value());
    CHECK(run->command == Command::Run);
    CHECK(run->opt_level == slang::codegen::OptLevel::O2);
    CHECK(run->run_args == std::vector<std::string>{"-x", "run"});

    const auto build = parse({"build", "--profile=alloc,coro", "-o", "x", "a.sl"});
    REQUIRE(build.has_value());
    CHECK(build->command == Command::Build);
    CHECK(build->output_path == "x");
    CHECK(build->profile_alloc);
    CHECK_FALSE(build->profile_region);
    CHECK(build->profile_coro);

    CHECK(build->error_format == slang::diag::ErrorFormat::Full);
    CHECK(parse({"check", "--error-format=short", "a.sl"})->error_format ==
          slang::diag::ErrorFormat::Short);

    CHECK(parse({"build"}).has_value());
    CHECK(parse({"check", "a.sl", "b.sl"}).has_value());
    CHECK(parse({"check", "-"}).has_value());
    CHECK(parse({"repl"})->command == Command::Repl);
    CHECK(parse({"build", "--emit", "ast", "-"})->emit == Emit::Ast);
    CHECK(parse({"build", "--emit=hir", "-"})->emit == Emit::Hir);
    CHECK(parse({"build", "--emit=obj", "-"})->emit == Emit::Obj);
    CHECK(parse({})->command == Command::Help);
    CHECK(parse({"--help"})->command == Command::Help);
    CHECK(parse({"--version"})->command == Command::Version);
    const auto run_help = parse({"run", "--help"});
    CHECK(run_help->command == Command::Help);
    CHECK(run_help->help_topic == Command::Run);
    CHECK(parse({"help", "test"})->help_topic == Command::Test);
    // The overview has no topic; 'help' has a help of its own.
    CHECK_FALSE(parse({})->help_topic.has_value());
    CHECK_FALSE(parse({"--help"})->help_topic.has_value());
    CHECK(parse({"help", "--help"})->help_topic == Command::Help);
    CHECK(parse({"help", "help"})->help_topic == Command::Help);
    std::ostringstream own;
    slang::driver::print_usage(own, Command::Help);
    CHECK(own.str().starts_with("Usage: slangc help [options] [<command>]"));
}

TEST_CASE("Wrong command lines are rejected", "[driver]")
{
    const std::vector<std::vector<const char*>> wrong = {
        {"bogus"},
        {"a.sl"},
        {"--bogus"},
        {"run"},
        {"run", "a.sl", "b.sl"},
        {"run", "a.sl", "--bogus"},
        {"run", "a.sl", "-o", "x"},
        {"run", "a.sl", "--emit-comments"},
        {"build", "a.sl", "b.sl"},
        {"build", "a.sl", "-o"},
        {"build", "a.sl", "--profile=bogus"},
        {"build", "a.sl", "--", "x"},
        {"check"},
        {"check", "--emit-obj", "a.sl"},
        {"check", "--error-format=bogus", "a.sl"},
        {"dump"},
        {"dump", "bogus", "a.sl"},
        {"dump", "ast"},
        {"dump", "ast", "a.sl", "b.sl"},
        {"repl", "a.sl"},
        {"explain"},
        {"build", "--emit=bogus", "a.sl"},
        {"build", "--emit-obj", "a.sl"},
        {"check", "--emit=ir", "a.sl"},
        {"run", "-O7", "a.sl"},
        {"check", "-O2", "a.sl"},
        {"explain", "--deny-warnings", "S0001"},
        {"help", "bogus"},
        {"run", "--fail-fast=yes", "a.sl"},
        {"run", "--asan", "a.sl"},
        {"run", "--race", "a.sl"},
        {"build", "--asan", "--race", "a.sl"},
    };
    for (const auto& args : wrong) {
        std::string line;
        for (const char* arg : args)
            line += std::string(" ") + arg;
        INFO("slangc" << line);
        CHECK_FALSE(parse(args).has_value());
    }
}

TEST_CASE("Flags that became commands name their replacement", "[driver]")
{
    const std::vector<std::pair<const char*, const char*>> replaced = {
        {"--run", "slangc run"},
        {"--repl", "slangc repl"},
        {"--dump-tokens", "slangc build --emit=tokens"},
        {"--dump-ast", "slangc build --emit=ast"},
        {"--emit-hir", "slangc build --emit=hir"},
        {"--emit-ir", "slangc build --emit=ir"},
        {"--no-tokens", "slangc check"},
    };
    for (const auto& [flag, command] : replaced) {
        INFO(flag);
        const auto first = parse({flag, "a.sl"});
        REQUIRE_FALSE(first.has_value());
        CHECK(first.error().contains(command));
        const auto later = parse({"check", "a.sl", flag});
        REQUIRE_FALSE(later.has_value());
        CHECK(later.error().contains(command));
    }
    CHECK(parse({"a.sl"}).error().contains("slangc run a.sl"));
}

TEST_CASE("build --emit=tokens prints tokens, or errors with a caret", "[driver]")
{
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

    const Outcome bad =
        run_command(Command::Build, "const bad = \"unclosed;", Emit::Tokens);
    CHECK(bad.status == 1);
    CHECK(bad.out.empty());
    CHECK(bad.err.contains("error[L0004]"));
    CHECK(bad.err.contains("^~~~~~~~~"));
}

TEST_CASE("check reports errors and prints nothing else", "[driver]")
{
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

TEST_CASE("explain prints the page of a code", "[driver][diag]")
{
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
    CHECK(one.out.ends_with("\nRule: ref.outlive (specification.md)\n"));

    const Outcome mixed = explain({"S9999", "RT0010"});
    CHECK(mixed.status == 1);
    CHECK(mixed.err.contains("S9999"));
    CHECK(mixed.out.contains("Output:\n\n    3\n"));

    for (const auto& code : slang::diag::all_codes()) {
        INFO(code.name);
        CHECK(slang::diag::error_page(code.code).starts_with("# "));
    }
}

TEST_CASE("build --emit prints the syntax tree, the HIR, or the IR", "[driver]")
{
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

TEST_CASE("build --emit with -o - prints to standard output", "[driver]")
{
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

TEST_CASE("build --emit=layout shows sizes, unused bytes and stack frames",
          "[driver]")
{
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

TEST_CASE("ReplSession evaluates expressions, persists vars/structs/funcs, and handles meta-commands",
          "[driver][repl]")
{
    using slang::driver::ReplSession;

    ReplSession repl;
    std::ostringstream out;
    std::ostringstream err;

    REQUIRE(repl.eval_line("1 + 2 * 3", out, err) == 0);
    CHECK(err.str().empty());
    CHECK(out.str().find("7 : i64") != std::string::npos);

    out.str("");
    REQUIRE(repl.eval_line("var x = 10;", out, err) == 0);
    REQUIRE(repl.eval_line("x = x + 5;", out, err) == 0);
    REQUIRE(repl.eval_line("x", out, err) == 0);
    CHECK(err.str().empty());
    CHECK(out.str().find("15 : i64") != std::string::npos);

    out.str("");
    const std::string struct_def = "struct Point { x: i64; y: i64; }";
    CHECK(ReplSession::is_input_complete(struct_def));
    CHECK_FALSE(ReplSession::is_input_complete("struct Point { x: i64;"));
    REQUIRE(repl.eval_line(struct_def, out, err) == 0);
    REQUIRE(repl.eval_line("Point.{ x: 3, y: 4 }", out, err) == 0);
    CHECK(out.str().find("Point.{ x: 3, y: 4 } : Point") != std::string::npos);

    out.str("");
    REQUIRE(repl.eval_line(":type Point.{ x: 1, y: 2 }", out, err) == 0);
    CHECK(out.str().find("Point") != std::string::npos);

    out.str("");
    REQUIRE(repl.eval_line(":ir 1 + 2", out, err) == 0);
    CHECK(out.str().find("define") != std::string::npos);

    out.str("");
    REQUIRE(repl.eval_line("import std.collections;", out, err) == 0);
    REQUIRE(repl.eval_line("collections.Vec![i64]().len()", out, err) == 0);
    CHECK(out.str() == "0 : usize\n");
    CHECK(repl.eval_line("import std.no_such_module;", out, err) == 1);
    CHECK(err.str().find("M0001") != std::string::npos);

    out.str("");
    REQUIRE(repl.eval_line(":reset", out, err) == 0);
    CHECK(out.str().find("session reset") != std::string::npos);

    CHECK(repl.eval_line(":quit", out, err) == -1);
}

TEST_CASE("Multi-module imports via slang.toml/slang.lock and AOT slangc build work E2E",
          "[driver][module][build]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_aot_multimod_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "app/math", ec);
    fs::create_directories(tmp / ".slang/vendor/extpkg/src", ec);

    {
        std::ofstream f(tmp / "slang.toml");
        f << "[package]\nname = \"demo\"\nentry = \"app\"\n\n[dependencies]\nextpkg = \"0.1.0\"\n";
    }
    {
        std::ofstream f(tmp / "slang.lock");
        f << "version = 1\n\n[[package]]\nname = \"extpkg\"\nversion = \"0.1.0\"\nroot = \".slang/vendor/extpkg/src\"\ndeps = []\n";
    }
    {
        std::ofstream f(tmp / "app/math/ops.sl");
        f << "pub struct Vec2 { x: i64; y: i64; pub fun new(x: i64, y: i64) -> Self { return Vec2.{ x: x, y: y }; } }\n"
          << "pub fun add_v(a: Vec2) -> i64 { return a.x + a.y; }\n";
    }
    {
        std::ofstream f(tmp / ".slang/vendor/extpkg/src/ext.sl");
        f << "pub const BONUS: i64 = 100;\n";
    }
    const fs::path entry_sl = tmp / "main.sl";
    {
        std::ofstream f(entry_sl);
        f << "import app.math as m;\n"
          << "import extpkg;\n"
          << "fun main() -> i64 {\n"
          << "    const v = m.Vec2(12, 30);\n"
          << "    return m.add_v(v) + extpkg.BONUS;\n"
          << "}\n";
    }

    // 1. Multi-module JIT run
    {
        DriverOptions opts;
        opts.command = Command::Run;
        opts.input_files = {entry_sl.string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        CHECK(driver.run(in, out, err) == 142);
        CHECK(err.str() == "");
        CHECK(out.str() == "");
    }

    // 2. Native AOT `slangc build` executable
    const fs::path exe_out = tmp / "demo_bin";
    {
        DriverOptions opts;
        opts.command = Command::Build;
        opts.allow_unused = true; // Not what this test is about.
        opts.output_path = exe_out.string();
        opts.input_files = {entry_sl.string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        CHECK(driver.run(in, out, err) == 0);
        CHECK(err.str() == "");
        REQUIRE(fs::exists(exe_out));
        const int rc = std::system(exe_out.string().c_str());
        CHECK(WIFEXITED(rc));
        CHECK(WEXITSTATUS(rc) == 142);
    }

    fs::remove_all(tmp, ec);
}

TEST_CASE("An object linked by hand behaves like the program that build makes",
          "[driver][module][build]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_object_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "greeting");
    std::ofstream(tmp / "slang.toml") << "[package]\nname = \"demo\"\n";
    std::ofstream(tmp / "greeting/greeting.sl")
        << "import std.env;\n"
        << "pub fun check() -> Result![(), str] {\n"
        << "    const name = env.arg(1).unwrap_or(\"nobody\");\n"
        << "    println(f\"hello {name}\");\n"
        << "    if name == \"nobody\" { return Result.Err(\"no name\"); }\n"
        << "    return Result.Ok(());\n"
        << "}\n";
    std::ofstream(tmp / "main.sl")
        << "import greeting;\n"
        << "fun main() -> Result![(), str] { return greeting.check(); }\n";

    const auto build = [&](const fs::path& output, bool emit_obj) {
        DriverOptions opts;
        opts.command = Command::Build;
        opts.allow_unused = true; // Not what this test is about.
        opts.emit = emit_obj ? Emit::Obj : Emit::Exe;
        opts.output_path = output.string();
        opts.input_files = {(tmp / "main.sl").string()};
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        CHECK(Driver(opts).run(in, out, err) == 0);
        CHECK(err.str() == "");
    };
    build(tmp / "built", false);
    build(tmp / "demo.o", true);
    const fs::path libraries =
        fs::read_symlink("/proc/self/exe").parent_path() / "../lib";
    const std::vector objects{tmp / "demo.o"};
    const std::vector archives{libraries / "runtime/libslang_rt.a",
                               libraries / "bigint/libslang_bigint.a"};
    const auto linked = slang::codegen::link_native_executable(
        objects, archives, tmp / "linked");
    INFO((linked ? std::string() : linked.error()));
    REQUIRE(linked.has_value());

    for (const std::vector<std::string>& args :
         {std::vector<std::string>{"you"}, std::vector<std::string>{}}) {
        const auto run = [&](const char* program) {
            std::vector<std::string> command{(tmp / program).string()};
            command.insert(command.end(), args.begin(), args.end());
            return run_process(ProcessRequest{.args = std::move(command)});
        };
        const auto built = run("built");
        const auto by_hand = run("linked");
        REQUIRE(built.has_value());
        REQUIRE(by_hand.has_value());
        CHECK(built->succeeded() == !args.empty());
        CHECK(built->out == (args.empty() ? "hello nobody\n" : "hello you\n"));
        CHECK(by_hand->describe() == built->describe());
        CHECK(by_hand->out == built->out);
        CHECK(by_hand->err == built->err);
    }
    fs::remove_all(tmp, ec);
}

TEST_CASE("Executables are linked without a shell, so any path works",
          "[driver][link]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_link_path_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    const fs::path dir = tmp / "it's \"$(exit 1)\" `x` & co";
    fs::create_directories(dir);
    {
        std::ofstream ofs(dir / "main.sl");
        ofs << "fun main() -> i32 { return 7; }\n";
    }

    const auto build_to = [&](const fs::path& exe_path, std::string& errors) {
        DriverOptions opts;
        opts.command = Command::Build;
        opts.allow_unused = true; // Not what this test is about.
        opts.output_path = exe_path.string();
        opts.input_files = {(dir / "main.sl").string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const int status = driver.run(in, out, err);
        errors = err.str();
        return status;
    };

    std::string errors;
    CHECK(build_to(dir / "program", errors) == 0);
    CHECK(errors == "");
    REQUIRE(fs::exists(dir / "program"));
    // Run under a plain name: this check is about the linker, not the shell.
    fs::rename(dir / "program", tmp / "program");
    const int rc = std::system((tmp / "program").string().c_str());
    CHECK(WIFEXITED(rc));
    CHECK(WEXITSTATUS(rc) == 7);

    // The output is an existing directory, so the linker itself fails.
    fs::create_directory(dir / "taken");
    CHECK(build_to(dir / "taken", errors) == 1);
    CHECK(errors.contains("error[link]"));

    fs::remove_all(tmp, ec);
}

TEST_CASE("DWARF -g, --frame-pointers, --profile, and --instrument-functions work E2E",
          "[driver][codegen][profile][dwarf]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_phase2_telemetry_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    const fs::path src_sl = tmp / "telemetry.sl";
    {
        std::ofstream f(src_sl);
        f << "@[no_profile]\n"
          << "fun secret(x: i64) -> i64 { return x + 1; }\n\n"
          << "fun work(n: i64) -> i64 {\n"
          << "    region r(cap: 256) {\n"
          << "        const s = f\"v={n}\";\n"
          << "        return secret(s.len() as i64);\n"
          << "    }\n"
          << "}\n\n"
          << "fun main() -> i64 {\n"
          << "    var sum: i64 = 0;\n"
          << "    for var i = 0; i < 3; i += 1 {\n"
          << "        sum += work(i);\n"
          << "    }\n"
          << "    return sum;\n"
          << "}\n";
    }

    // 1. Verify -g and --frame-pointers in emitted IR
    {
        DriverOptions opts;
        opts.command = Command::Build;
        opts.allow_unused = true; // Not what this test is about.
        opts.emit = Emit::Ir;
        opts.emit_debug_info = true;
        opts.frame_pointers = true;
        opts.input_files = {src_sl.string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        CHECK(driver.run(in, out, err) == 0);
        CHECK(err.str() == "");
        const std::string ir = out.str();
        CHECK(ir.find("!DICompileUnit") != std::string::npos);
        CHECK(ir.find("!DISubprogram") != std::string::npos);
        CHECK(ir.find("\"frame-pointer\"=\"all\"") != std::string::npos);
    }

    // 2. Build native AOT binary with -g --frame-pointers --profile --instrument-functions
    const fs::path exe_out = tmp / "telemetry_bin";
    const fs::path prof_out = tmp / "prof.json";
    const fs::path trace_out = tmp / "trace.json";
    {
        DriverOptions opts;
        opts.command = Command::Build;
        opts.allow_unused = true; // Not what this test is about.
        opts.emit_debug_info = true;
        opts.frame_pointers = true;
        opts.profile_alloc = true;
        opts.profile_region = true;
        opts.profile_coro = true;
        opts.instrument_functions = true;
        opts.output_path = exe_out.string();
        opts.input_files = {src_sl.string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        CHECK(driver.run(in, out, err) == 0);
        CHECK(err.str() == "");
        REQUIRE(fs::exists(exe_out));

        const std::string cmd =
            "SLANG_PROFILE_OUT=\"" + prof_out.string() +
            "\" SLANG_TRACE_OUT=\"" + trace_out.string() + "\" \"" +
            exe_out.string() + "\"";
        const int rc = std::system(cmd.c_str());
        CHECK(WIFEXITED(rc));
        // "v=0".."v=2" have len 3, secret(3)=4, 3 * 4 = 12
        CHECK(WEXITSTATUS(rc) == 12);

        REQUIRE(fs::exists(prof_out));
        REQUIRE(fs::exists(trace_out));

        auto read_all = [](const fs::path& p) {
            std::ifstream ifs(p);
            return std::string(std::istreambuf_iterator<char>(ifs),
                               std::istreambuf_iterator<char>());
        };
        const std::string prof_json = read_all(prof_out);
        CHECK(prof_json.find("\"region_creates\": 3") != std::string::npos);
        CHECK(prof_json.find("\"region_drops\": 3") != std::string::npos);
        CHECK(prof_json.find("\"alloc_count\": 0") == std::string::npos);

        const std::string trace_json = read_all(trace_out);
        CHECK(trace_json.find("\"name\": \"work\", \"calls\": 3") !=
              std::string::npos);
        CHECK(trace_json.find("\"secret\"") == std::string::npos);
    }

    fs::remove_all(tmp, ec);
}

TEST_CASE("The result of main becomes the exit status", "[driver][codegen]")
{
    const std::string err_main = R"SL(import std.core;
import std.io;
fun main() -> core.Result![(), io.IoError] { return core.Result.Err(io.IoError.NotFound); }
)SL";
    CHECK(run_std_program("slang_main_err_test", err_main) == 1);
    CHECK(run_std_program("slang_main_ok_test", R"SL(import std.core;
fun main() -> core.Result![(), str] { return core.Result.Ok(()); }
)SL") == 0);
    CHECK(run_std_program("slang_main_void_test", "fun main() { }") == 0);
    CHECK(run_std_program("slang_main_i32_test",
                          "fun main() -> i32 { return 7; }") == 7);

    const auto run = [](const std::string& src) {
        const Outcome res = run_command(Command::Run, src);
        CHECK(res.out == "");
        return std::format("{} {}", res.status,
                           res.err.substr(0, res.err.find(']')));
    };
    CHECK(run("fun main() -> i32 { return -3; }") == "-3 ");
    CHECK(run("fun main() { }") == "0 ");
    CHECK(run("fun main() -> str { return \"a\"; }") == "1 error[S0036");
    CHECK(run("fun main(a: i64) -> i64 { return a; }") == "1 error[S0036");
    CHECK(run("fun f() { }") == "1 error[S0036");
}

TEST_CASE("Errors in an imported module name its file", "[driver][diag]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_import_error_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "util", ec);
    std::ofstream(tmp / "util/util.sl") << "\n\npub fun broken() -> i64 { return nope; }\n";
    std::ofstream(tmp / "main.sl")
        << "import util;\nfun main() -> i64 { return util.broken(); }\n";

    DriverOptions opts;
    opts.command = Command::Build;
    opts.allow_unused = true; // Not what this test is about.
    opts.emit = Emit::Hir;
    opts.input_files = {(tmp / "main.sl").string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) != 0);
    CHECK(err.str().find("util.sl:3:") != std::string::npos);
    CHECK(err.str().find("pub fun broken") != std::string::npos);
    CHECK(err.str().find("main.sl") == std::string::npos);
    fs::remove_all(tmp, ec);
}

TEST_CASE("An entry file named without a directory finds its modules",
          "[driver][e2e][modules]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_bare_entry_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "tables", ec);
    // `B` and `C` name constants of their own module.
    std::ofstream(tmp / "tables/tables.sl")
        << "const A = 2;\npub const B = A + 1;\n"
           "pub const C: [B]u8 = [7 as u8; B];\n";
    std::ofstream(tmp / "main.sl")
        << "import tables;\nfun main() -> i32 {\n"
           "    return (tables.B + tables.C[2] as i64 + "
           "tables.C.len() as i64) as i32;\n}\n";

    DriverOptions opts;
    opts.command = Command::Run;
    opts.input_files = {"main.sl"};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const fs::path before = fs::current_path();
    fs::current_path(tmp);
    const int rc = driver.run(in, out, err);
    fs::current_path(before);
    CHECK(rc == 13);
    CHECK(err.str() == "");
    CHECK(out.str() == "");
    fs::remove_all(tmp, ec);
}

TEST_CASE("build without a file builds the project around it",
          "[driver][e2e][modules]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_project_build_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "app/util", ec);

    const auto build = [&tmp](const fs::path& from) {
        DriverOptions opts;
        opts.command = Command::Build;
        opts.allow_unused = true; // Not what this test is about.
        opts.output_path = (tmp / "program").string();
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const fs::path before = fs::current_path();
        fs::current_path(from);
        const int rc = driver.run(in, out, err);
        fs::current_path(before);
        CHECK((rc == 0) == err.str().empty());
        return rc;
    };

    std::ofstream(tmp / "slang.toml")
        << "[package]\nname = \"demo\"\nentry = \"app\"\n";
    CHECK(build(tmp) == 1); // no app/main.sl
    std::ofstream(tmp / "app/main.sl")
        << "import util;\nfun main() -> i32 { return util.seven(); }\n";
    std::ofstream(tmp / "app/util/util.sl")
        << "pub fun seven() -> i32 { return 7; }\n";
    CHECK(build(tmp) == 0);
    CHECK(build(tmp / "app/util") == 0);
    const int rc = std::system((tmp / "program").string().c_str());
    CHECK(WIFEXITED(rc));
    CHECK(WEXITSTATUS(rc) == 7);
    fs::remove_all(tmp, ec);
}

TEST_CASE("Imports that cannot be loaded are reported where they stand",
          "[driver][modules][diag]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_bad_import_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp / "a", ec);
    fs::create_directories(tmp / "b", ec);

    const auto check = [&tmp] {
        DriverOptions opts;
        opts.command = Command::Check;
        opts.error_format = slang::diag::ErrorFormat::Short;
        opts.input_files = {(tmp / "main.sl").string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        CHECK(driver.run(in, out, err) == 1);
        return err.str();
    };

    // Every missing module and every error of syntax, not only the first.
    std::ofstream(tmp / "main.sl") << "import a;\nimport gone;\n";
    std::ofstream(tmp / "a/a.sl") << "\nimport lost;\nfun ) {}\n";
    std::string errors = check();
    CHECK(errors.contains("main.sl:2:1: error[M0001]"));
    CHECK(errors.contains("a.sl:2:1: error[M0001]"));
    CHECK(errors.contains("a.sl:3:5: error[P0001]"));

    std::ofstream(tmp / "main.sl") << "import a;\n";
    std::ofstream(tmp / "a/a.sl") << "import b;\n";
    std::ofstream(tmp / "b/b.sl") << "\nimport a;\n";
    errors = check();
    CHECK(errors.contains("b.sl:2:1: error[M0002]"));
    CHECK(std::ranges::count(errors, '\n') == 1);
    fs::remove_all(tmp, ec);
}

TEST_CASE("run, test, and -O0 check for overflow, other builds when told",
          "[driver]")
{
    const auto checks = [](std::vector<const char*> args) {
        args.push_back("a.sl");
        const auto options = parse(std::move(args));
        REQUIRE(options.has_value());
        return checks_overflow(*options);
    };
    CHECK(checks({"run"}));
    CHECK(checks({"run", "-O3"}));
    CHECK(checks({"build"}));
    CHECK(checks({"build", "-O2", "--overflow-checks"}));
    CHECK_FALSE(checks({"build", "-O1"}));
    CHECK_FALSE(checks({"build", "--emit=ir", "-O3"}));
}

TEST_CASE("Warnings concern only the code that the author wrote",
          "[driver][module][warnings]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_warnings_test";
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
    write("app/util/util.sl",
          "pub fun two() -> i64 { const unused = 2; return 2; }\n");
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

TEST_CASE("Every command has its own help, and misspelt words a suggestion",
          "[driver][cli]")
{
    const auto run = [](std::vector<const char*> args) {
        const auto opts = parse(std::move(args));
        REQUIRE(opts.has_value());
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        CHECK(Driver(*opts).run(in, out, err) == 0);
        CHECK(err.str().empty());
        return out.str();
    };
    for (const char* command :
         {"run", "build", "check", "test", "explain", "repl", "help"}) {
        INFO(command);
        const std::string help = run({command, "--help"});
        CHECK(help.starts_with(std::string("Usage: slangc ") + command));
        CHECK(run({"help", command}) == help);
        CHECK(run({command, "-h"}) == help);
        // Lines fit a terminal of 80 columns.
        for (const auto line : std::views::split(help, '\n'))
            CHECK(std::string_view(line).size() <= 80);
    }
    CHECK(run({"build", "--help"}).contains("--emit="));
    CHECK_FALSE(run({"check", "--help"}).contains("--emit="));
    CHECK(run({"help"}).contains("'slangc help <command>'"));
    CHECK(run({"--version"}).starts_with("slangc "));

    CHECK(parse({"biuld", "a.sl"}).error().contains("did you mean 'build'?"));
    CHECK(parse({"build", "--emti=ir", "a.sl"})
              .error()
              .contains("did you mean '--emit'?"));
    CHECK(parse({"dump", "ir", "a.sl"})
              .error()
              .contains("'slangc dump ir' is now 'slangc build --emit=ir'"));
    CHECK(parse({"check", "--emit=ir", "a.sl"})
              .error()
              .contains("'--emit' is for 'slangc build'"));
    CHECK(parse({"build", "--emit-obj", "a.sl"}).error().contains("--emit=obj"));
}

TEST_CASE("Text that --emit names goes to the file of -o", "[driver][cli]")
{
    namespace fs = std::filesystem;
    const fs::path file = fs::temp_directory_path() / "slang_emit_hir.txt";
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
    fs::remove(file, ec);
}

TEST_CASE("build stops at names that are never used, unless told to go on", "[driver]")
{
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
