#include <catch2/catch_test_macros.hpp>

#include <array>
#include <sstream>

#include "slang/driver/driver.hpp"
#include "slang/driver/repl.hpp"

using namespace slang::driver;
using namespace slang::support;

TEST_CASE("Driver parses CLI logging and mode options", "[driver]")
{
    const std::array<const char*, 6> argv = {
        "slangc", "--log-level=debug", "--log-filter=lexer,driver",
        "--emit-comments", "--no-tokens", "input.sl",
    };

    auto opts = parse_cli_args(static_cast<int>(argv.size()), argv.data());
    REQUIRE(opts.has_value());
    CHECK(opts->log_level == LogLevel::Debug);
    CHECK(has_category(opts->log_categories, LogCategory::Lexer));
    CHECK(has_category(opts->log_categories, LogCategory::Driver));
    CHECK_FALSE(has_category(opts->log_categories, LogCategory::Codegen));
    CHECK(opts->emit_comments);
    CHECK_FALSE(opts->dump_tokens);
    REQUIRE(opts->input_files.size() == 1);
    CHECK(opts->input_files[0] == "input.sl");

    const std::array<const char*, 2> bad_argv = {"slangc", "--bogus-flag"};
    CHECK_FALSE(parse_cli_args(2, bad_argv.data()).has_value());
}

TEST_CASE("Driver executes buffer mode with token output and caret errors",
          "[driver]")
{
    {
        DriverOptions opts;
        opts.log_level = LogLevel::Debug;
        opts.log_categories = LogCategory::Lexer | LogCategory::Driver;
        Driver driver(opts);

        std::istringstream in("fun main() { return 0z10; }");
        std::ostringstream out;
        std::ostringstream err;
        std::ostringstream logs;

        CHECK(driver.run(in, out, err, &logs) == 0);
        CHECK(err.str().empty());
        CHECK(out.str().find("KW_FUN") != std::string::npos);
        CHECK(out.str().find("NUM = 0z10") != std::string::npos);
        CHECK(logs.str().find("[debug][driver] begin driver_run") !=
              std::string::npos);
    }

    {
        Driver driver(DriverOptions{});
        std::istringstream in("const bad = \"unclosed;");
        std::ostringstream out;
        std::ostringstream err;

        CHECK(driver.run(in, out, err) == 1);
        CHECK(out.str().empty());
        CHECK(err.str().find("error[L0004]: unterminated string literal") !=
              std::string::npos);
        CHECK(err.str().find("^~~~~~~~~") != std::string::npos);
    }
}

TEST_CASE("Driver interactive mode handles multiline nested block comments",
          "[driver]")
{
    DriverOptions opts;
    opts.interactive = true;
    Driver driver(opts);

    std::istringstream in("1 /* outer\n/* inner */ end */ + 2\nexit\n");
    std::ostringstream out;
    std::ostringstream err;

    CHECK(driver.run(in, out, err) == 0);
    CHECK(err.str().empty());
    CHECK(out.str().find("... ") != std::string::npos);
    CHECK(out.str().find("NUM = 1") != std::string::npos);
    CHECK(out.str().find("OP_ADD") != std::string::npos);
    CHECK(out.str().find("NUM = 2") != std::string::npos);
}

TEST_CASE("Driver supports --dump-ast and --emit-hir modes", "[driver]")
{
    const std::string src = "fun add(a: i64, b: i64) -> i64 { return a + b; }";

    {
        DriverOptions opts;
        opts.dump_ast = true;
        opts.dump_tokens = false;
        Driver driver(opts);

        std::istringstream in(src);
        std::ostringstream out;
        std::ostringstream err;
        CHECK(driver.run(in, out, err) == 0);
        CHECK(err.str().empty());
        CHECK(out.str().find("(fun add") != std::string::npos);
    }

    {
        DriverOptions opts;
        opts.emit_hir = true;
        opts.dump_tokens = false;
        Driver driver(opts);

        std::istringstream in(src);
        std::ostringstream out;
        std::ostringstream err;
        CHECK(driver.run(in, out, err) == 0);
        CHECK(err.str().empty());
        CHECK(out.str().find("hir module <stdin>") != std::string::npos);
        CHECK(out.str().find("fun add(") != std::string::npos);
    }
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
    REQUIRE(repl.eval_line(":reset", out, err) == 0);
    CHECK(out.str().find("session reset") != std::string::npos);

    CHECK(repl.eval_line(":quit", out, err) == -1);
}
