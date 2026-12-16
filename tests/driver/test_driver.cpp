/// @file
/// @brief The command line, the REPL, modules, and compiled programs.

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string>

#include "slang/driver/driver.hpp"
#include "slang/driver/repl.hpp"
#include "slang/support/logger.hpp"
#include "std_program.hpp"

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
        CHECK(err.str() == "");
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
        CHECK(err.str() == "");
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
        opts.run_jit = true;
        opts.dump_tokens = false;
        opts.input_files = {entry_sl.string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        CHECK(driver.run(in, out, err) == 0);
        CHECK(err.str() == "");
        CHECK(out.str().find("142") != std::string::npos);
    }

    // 2. Native AOT `slangc build` executable
    const fs::path exe_out = tmp / "demo_bin";
    {
        DriverOptions opts;
        opts.build_exe = true;
        opts.dump_tokens = false;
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
        opts.build_exe = true;
        opts.dump_tokens = false;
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
          << "    region r[256] {\n"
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
        opts.emit_ir = true;
        opts.dump_tokens = false;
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
        opts.build_exe = true;
        opts.dump_tokens = false;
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
        DriverOptions opts;
        opts.run_jit = true;
        opts.dump_tokens = false;
        Driver driver(opts);
        std::istringstream in(src);
        std::ostringstream out;
        std::ostringstream err;
        const int rc = driver.run(in, out, err);
        return std::format("{} {}{}", rc, out.str(),
                           err.str().substr(0, err.str().find(']')));
    };
    CHECK(run("fun main() -> i32 { return -3; }") == "0 -3\n");
    CHECK(run("fun main() { }") == "0 0\n");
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
    opts.emit_hir = true;
    opts.dump_tokens = false;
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
    opts.run_jit = true;
    opts.dump_tokens = false;
    opts.input_files = {"main.sl"};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const fs::path before = fs::current_path();
    fs::current_path(tmp);
    const int rc = driver.run(in, out, err);
    fs::current_path(before);
    CHECK(rc == 0);
    CHECK(err.str() == "");
    CHECK(out.str() == "13\n");
    fs::remove_all(tmp, ec);
}
