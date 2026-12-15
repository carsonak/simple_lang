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

TEST_CASE("Pure-simple_lang std.{core,collections,io,env,sync} work E2E",
          "[driver][std][e2e]")
{
    namespace fs = std::filesystem;
    const fs::path std_dir = SLANG_SOURCE_STD_DIR;

    const fs::path tmp = fs::temp_directory_path() / "slang_std_phase3_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    const fs::path main_sl = tmp / "main.sl";
    {
        std::ofstream f(main_sl);
        f << "import std.core;\n"
          << "import std.collections;\n"
          << "import std.io;\n"
          << "import std.env;\n"
          << "import std.sync;\n\n"
          << "fun main() -> i64 {\n"
          << "    var v = collections.Vec![i64](4);\n"
          << "    v.push(30);\n"
          << "    v.push(10);\n"
          << "    v.push(20);\n"
          << "    v.sort_by(core.compare![i64]);\n"
          << "    const v0 = match v.get(0) {\n"
          << "        core.Option.Some(x) => x.*,\n"
          << "        core.Option.None => 0,\n"
          << "    };\n\n"
          << "    var hm = collections.HashMap![str, i64](8);\n"
          << "    hm.insert(\"alpha\", 7);\n"
          << "    hm.insert(\"beta\", 13);\n"
          << "    const hv = match hm.get(\"alpha\") {\n"
          << "        core.Option.Some(x) => x.*,\n"
          << "        core.Option.None => 0,\n"
          << "    };\n\n"
          << "    var dq = collections.Deque![i64](4);\n"
          << "    dq.push_back(5);\n"
          << "    dq.push_front(2);\n"
          << "    const dq_f = match dq.pop_front() {\n"
          << "        core.Option.Some(x) => x,\n"
          << "        core.Option.None => 0,\n"
          << "    };\n\n"
          << "    var hp = collections.BinaryHeap![i64](4);\n"
          << "    hp.push(3);\n"
          << "    hp.push(9);\n"
          << "    hp.push(1);\n"
          << "    const hp_top = match hp.pop() {\n"
          << "        core.Option.Some(x) => x,\n"
          << "        core.Option.None => 0,\n"
          << "    };\n\n"
          << "    var sb = String();\n"
          << "    sb.push_str(\"ok\");\n\n"
          << "    var cur = io.Cursor(sb.as_str().as_bytes());\n"
          << "    const has_cwd = env.cwd().is_ok();\n\n"
          << "    var mu = sync.Mutex![i64](40);\n"
          << "    {\n"
          << "        var g = mu.lock();\n"
          << "        g.set(g.get().* + 2);\n"
          << "    }\n"
          << "    const mu_v = mu.lock().get().*;\n\n"
          << "    var at = sync.AtomicI64(5);\n"
          << "    at.fetch_add(3);\n\n"
          << "    const cwd_bonus: i64 = if has_cwd { yield 1; } else { yield 0; };\n"
          << "    return v0 + hv + dq_f + hp_top + (cur.position() as i64) + (sb.len() as i64) + mu_v + at.load() + cwd_bonus;\n"
          << "}\n";
    }

    const fs::path exe_out = tmp / "std_test_bin";
    DriverOptions opts;
    opts.build_exe = true;
    opts.dump_tokens = false;
    opts.std_path = std_dir.string();
    opts.output_path = exe_out.string();
    opts.input_files = {main_sl.string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) == 0);
    CHECK(err.str() == "");
    REQUIRE(fs::exists(exe_out));

    const int rc = std::system(exe_out.string().c_str());
    CHECK(WIFEXITED(rc));
    // v0(10) + hv(7) + dq_f(2) + hp_top(9) + cur_pos(0) + sb_len(2) + mu_v(42) + at(8) + cwd(1) = 81
    CHECK(WEXITSTATUS(rc) == 81);

    fs::remove_all(tmp, ec);
}

namespace {

/// @brief Compiles a program against the in-tree std, runs it, and returns its exit code.
/// @param name Unique name of the temporary build directory.
/// @param src Complete source of `main.sl`.
/// @return Exit code, or -1 when building or running fails.
/// @note The program runs inside its build directory, which is removed afterwards.
/// @note ASan builds report leaks and memory errors through the exit code.
int run_std_program(const std::string& name, const std::string& src)
{
    namespace fs = std::filesystem;
    const fs::path std_dir = SLANG_SOURCE_STD_DIR;

    const fs::path tmp = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    const fs::path main_sl = tmp / "main.sl";
    std::ofstream(main_sl) << src;

    const fs::path exe_out = tmp / "program";
    DriverOptions opts;
    opts.build_exe = true;
    opts.dump_tokens = false;
    opts.std_path = std_dir.string();
    opts.output_path = exe_out.string();
    opts.input_files = {main_sl.string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) == 0);
    CHECK(err.str() == "");
    if (!fs::exists(exe_out))
        return -1;
    const int rc =
        std::system(std::format("cd '{}' && ./program", tmp.string()).c_str());
    fs::remove_all(tmp, ec);
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

/// @brief Compiles a program that imports std and should be rejected.
/// @param name Unique temporary directory name.
/// @param src Contents of `main.sl`.
/// @return The diagnostics printed by the driver.
std::string std_errors(const std::string& name, const std::string& src)
{
    namespace fs = std::filesystem;
    const fs::path std_dir = SLANG_SOURCE_STD_DIR;
    const fs::path tmp = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    std::ofstream(tmp / "main.sl") << src;
    DriverOptions opts;
    opts.build_exe = true;
    opts.dump_tokens = false;
    opts.std_path = std_dir.string();
    opts.output_path = (tmp / "program").string();
    opts.input_files = {(tmp / "main.sl").string()};
    Driver driver(opts);
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    CHECK(driver.run(in, out, err) != 0);
    fs::remove_all(tmp, ec);
    return err.str();
}

} // namespace

TEST_CASE("std containers, Rc, and Mutex own and destroy their elements",
          "[driver][std][e2e][ownership]")
{
    // Destructors append their id as a digit to `log`; a non-zero result names
    // the first failed check. Every D shares `log`, so it is a Cell.
    CHECK(run_std_program("slang_std_ownership_test", R"SL(import std.core;
import std.collections;
import std.sync;

struct D {
    id: i64;
    log: *core.Cell![i64];
    fun drop(self: *mut Self) { self.log.set(self.log.get() * 10 + self.id); }
}
fun mk(id: i64, log: *core.Cell![i64]) -> D { return D.{ id: id, log: log }; }
fun by_id(a: *D, b: *D) -> core.Ordering { return core.compare![i64](a.id.&, b.id.&); }

fun main() -> i64 {
    const log = core.Cell(0);
    const l = log.&;
    {
        var v = collections.Vec![D]();
        for var i: i64 = 3; i > 0; i -= 1 { v.push(mk(i, l)); }
        v.sort_by(by_id);
        if log.get() != 0 { return 1; }
        v.set(1, mk(7, l));
        if log.get() != 2 { return 2; }
        match v.pop() { core.Option.Some(d) => { if d.id != 3 { return 3; } } core.Option.None => {} }
        if log.get() != 23 { return 4; }
        match v.get(0) { core.Option.Some(p) => { if p.id != 1 { return 5; } } core.Option.None => { return 6; } }
    }
    if log.get() != 2371 { return 7; }

    log.set(0);
    {
        var m = collections.HashMap![str, D]();
        for var i: i64 = 0; i < 2; i += 1 { m.insert("a", mk(i + 1, l)); }
        m.insert("b", mk(3, l));
        if log.get() != 1 { return 8; }
        match m.remove("b") { core.Option.Some(d) => { if d.id != 3 { return 9; } } core.Option.None => { return 10; } }
        if m.contains("b") or log.get() != 13 { return 11; }
    }
    if log.get() != 132 { return 12; }

    var h = collections.HashMap![i64, i64]();
    for var i: i64 = 0; i < 2000; i += 1 { h.insert(i, i * 2); h.remove(i - 3); }
    if h.len() != 3 or h.capacity > 64 { return 13; }

    log.set(0);
    {
        var q = collections.Deque![D](2);
        q.push_back(mk(1, l)); q.push_back(mk(2, l)); q.push_front(mk(3, l));
        q.pop_front();
        if log.get() != 3 { return 14; }
        const r = core.Rc![D](mk(5, l));
        const r2 = r.clone();
        if r2.get().id != 5 { return 15; }
        var mu = sync.Mutex![D](mk(6, l));
        mu.lock().set(mk(8, l));
        if log.get() != 36 { return 16; }
    }
    if log.get() != 368521 { return 17; }

    var big = collections.BinaryHeap![bigint]();
    big.push(5); big.push(9); big.push(7);
    var s: bigint = 0;
    for { match big.pop() { core.Option.Some(x) => { s = s * 10 + x; } core.Option.None => { break; } } }
    if s != 975 { return 18; }
    var nums = collections.Vec![i64]();
    nums.push(2); nums.push(1);
    collections.sort(nums.&mut);
    if nums.get_unchecked(0).* != 1 { return 19; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std.fs reads, writes, and replaces files without leaving debris",
          "[driver][std][e2e][fs]")
{
    // A non-zero result names the first failed check; 99 is an I/O error.
    CHECK(run_std_program("slang_std_fs_test", R"SL(import std.core;
import std.collections;
import std.env;
import std.io;
import std.fs;

type Edited = core.Result![collections.Vec![u8], io.IoError];

fun double_it(old: []u8) -> Edited {
    var v = collections.Vec![u8]();
    for var i: usize = 0; i < old.len() * 2; i += 1 { v.push(old[i % old.len()]); }
    return Edited.Ok(v);
}
fun refuse(old: []u8) -> Edited { return Edited.Err(io.IoError.InvalidInput); }
fun start(old: []u8) -> Edited {
    var v = collections.Vec![u8]();
    if old.len() == 0 { v.push(33); }
    return Edited.Ok(v);
}

type Res = core.Result![i64, io.IoError];

fun is(path: str, want: str) -> bool {
    return match fs.read_all(path) { core.Result.Ok(b) => b.as_str() == want, core.Result.Err(_) => false, };
}

@[unsafe]
fun run() -> core.Result![i64, io.IoError] {
    fs.create_dir("sub")?;
    const a = "sub/a.txt";
    fs.write_all(a, "hello".as_bytes())?;
    fs.append_all(a, " world".as_bytes())?;
    if not is(a, "hello world") { return Res.Ok(1); }

    fs.set_permissions(a, fs.Permissions(0o600))?;
    const md = fs.metadata(a)?;
    if md.size != 11 or md.mode != 0o600 or not md.is_file or md.is_dir or md.mtime_ns <= 0 { return Res.Ok(2); }
    if not fs.metadata("sub")?.is_dir { return Res.Ok(3); }

    fs.edit_atomic(a, double_it)?;
    if not is(a, "hello worldhello world") or fs.metadata(a)?.mode != 0o600 { return Res.Ok(4); }
    match fs.edit_atomic(a, refuse) { core.Result.Ok(_) => { return Res.Ok(5); } core.Result.Err(_) => {} }
    if not is(a, "hello worldhello world") { return Res.Ok(6); }
    fs.edit_atomic("sub/new", start)?;
    if not is("sub/new", "!") { return Res.Ok(7); }
    fs.remove("sub/new")?;
    // The rename over a directory fails after the replacement was written.
    fs.create_dir("sub/d")?;
    match fs.edit_atomic("sub/d", start) { core.Result.Ok(_) => { return Res.Ok(8); } core.Result.Err(_) => {} }
    fs.remove_dir("sub/d")?;

    const b = "sub/b.txt";
    fs.rename(a, b)?;
    {
        var f = fs.File.open_rw(b)?;
        f.truncate(5)?;
        if f.pwrite(1, str_ptr("AB"), 2)? != 2 { return Res.Ok(9); }
        if f.seek(io.SeekFrom.End(-2))? != 3 { return Res.Ok(10); }
        var rest = collections.ByteBuf();
        if f.read_to_end(rest.&mut)? != 2 or rest.as_str() != "lo" { return Res.Ok(11); }
        f.sync()?;
        f.close()?;
        f.close()?;
    }
    if not is(b, "hABlo") { return Res.Ok(12); }
    const again = match fs.File.open_with(b, fs.OpenOptions.create().exclusive()) {
        core.Result.Err(e) => match e { io.IoError.AlreadyExists => true, _ => false, },
        core.Result.Ok(_) => false,
    };
    if not again { return Res.Ok(13); }
    const gone = match fs.File.open(a) {
        core.Result.Err(e) => match e { io.IoError.NotFound => true, _ => false, },
        core.Result.Ok(_) => false,
    };
    if not gone { return Res.Ok(14); }
    fs.remove(b)?;
    // Fails unless every temporary file is gone as well.
    fs.remove_dir("sub")?;
    return Res.Ok(0);
}

fun main() -> i64 {
    return match run() { core.Result.Ok(n) => n, core.Result.Err(_) => 99, };
}
)SL") == 0);
}

TEST_CASE("std containers allocate from the active region",
          "[driver][std][e2e][regions]")
{
    CHECK(run_std_program("slang_std_region_test", R"SL(import std.core;
import std.collections;

struct D {
    log: *mut i64;
    fun drop(self: *mut Self) { self.log.* += 1; }
}
fun build(n: i64) -> collections.HashMap![i64, collections.Vec![i64]] {
    var m = collections.HashMap![i64, collections.Vec![i64]]();
    for var i: i64 = 0; i < n; i += 1 {
        var v = collections.Vec![i64]();
        for var j: i64 = 0; j < i; j += 1 { v.push(j); }
        m.insert(i, move v);
    }
    return m;
}
fun work(out: Chan![i64]) {
    var v = collections.Vec![i64]();
    for var i: i64 = 0; i < 1000; i += 1 { v.push(i); }
    out <- if v.arena.is_region() { yield -1; } else { yield v.len() as i64; };
}

fun main() -> i64 {
    var log: i64 = 0;
    var outer = collections.Vec![i64]();
    region {
        // A callee gets a region only when the call hands it one.
        const plain = build(2);
        if plain.arena.is_region() { return 9; }
        const m = build@(region: active_region())(50);
        if not m.arena.is_region() { return 1; }
        match m.get(40) {
            core.Option.Some(v) => { if not v.arena.is_region() or v.len() != 40 { return 2; } }
            core.Option.None => { return 3; }
        }
        // Elements are still destroyed, and a container from outside stays there.
        var d = collections.Vec![D]();
        for var i = 0; i < 20; i += 1 { d.push(D.{ log: log.&mut }); outer.push(i as i64); }
        if outer.arena.is_region() { return 4; }
        var q = collections.Deque![i64](2);
        for var i: i64 = 0; i < 9; i += 1 { q.push_front(i); }
        match q.pop_back() { core.Option.Some(x) => { if x != 0 { return 5; } } core.Option.None => { return 6; } }
        // A coroutine must not allocate from the region of its spawner.
        const ch = Chan![i64](1);
        cor work(ch);
        const n = <-ch;
        if n != 1000 { return 7; }
    }
    if log != 20 or outer.len() != 20 { return 8; }
    return 0;
}
)SL") == 0);

    // A container moved into one that lives longer is copied out of the
    // region, since the callee may keep it.
    CHECK(run_std_program("slang_std_region_stale_test", R"SL(import std.core;
import std.collections;
fun main() -> i64 {
    var outer = collections.Vec![collections.Vec![i64]]();
    region { var t = collections.Vec![i64](); t.push(7); outer.push(move t); }
    match outer.get(0) {
        core.Option.Some(v) => { return v.as_slice().len() as i64; }
        core.Option.None => { return 0; }
    }
}
)SL") == 1);
}

TEST_CASE("Invalid indexes, slices, and divisors stop the program",
          "[driver][e2e][safety]")
{
    // A trap aborts, which the shell reports as 134.
    const auto stops = [](const std::string& body) {
        return run_std_program("slang_trap_test",
                               "fun main() -> i32 { " + body + " }\n") == 134;
    };
    CHECK(stops("var a = [1, 2, 3]; var i = 3; return a[i] as i32;"));
    CHECK(stops("var a = [1, 2, 3]; var i = -1; a[i] = 9; return 0;"));
    CHECK(stops("var a = [1, 2, 3]; const s = a[0..]; var i = 7; "
                "return s[i] as i32;"));
    CHECK(stops("var a = [1, 2, 3]; var n = 9; return a[0..n].len() as i32;"));
    CHECK(stops("var a = [1, 2, 3]; var n = 2; return a[n..1].len() as i32;"));
    CHECK(stops("const s = \"abc\"; var n = 4; return s[n..].len() as i32;"));
    CHECK(stops("var d = 0; return (5 / d) as i32;"));
    CHECK(stops("var d: u8 = 0; return (5 % d) as i32;"));

    CHECK(run_std_program("slang_arith_edge_test", R"SL(fun main() -> i32 {
    var min: i8 = -128;
    var minus: i8 = -1;
    if min / minus != min or min % minus != 0 { return 1; }
    var one: i64 = 1;
    var far: i64 = 70;
    var back: i64 = -1;
    if one << far != 0 or one >> far != 0 or one << back != 0 { return 2; }
    var neg: i64 = -8;
    if neg >> far != -1 { return 3; }
    var small: u8 = 255;
    var eight: u8 = 8;
    if small >> eight != 0 or small << eight != 0 { return 4; }
    small <<= eight;
    if small != 0 { return 5; }
    var a = [1, 2, 3];
    var end = 3;
    if a[end..].len() != 0 or a[0..end].len() != 3 { return 6; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Buffered readers and writers wrap any reader or writer",
          "[driver][std][e2e][io]")
{
    CHECK(run_std_program("slang_std_buffered_io_test", R"SL(import std.core;
import std.collections;
import std.fs;
import std.io;

/// Hands out one byte per read.
struct Trickle {
    src: io.Cursor;
    pub fun read(self: *mut Self, buf: *mut u8, len: usize) -> core.Result![usize, io.IoError] { return self.src.read(buf, 1); }
}
/// Accepts two bytes per write and fails once `left` runs out.
struct Choppy {
    out: *mut collections.ByteBuf;
    left: i64;
    @[unsafe]
    pub fun write(self: *mut Self, src: *u8, len: usize) -> core.Result![usize, io.IoError] {
        if self.left == 0 { return core.Result.Err(io.IoError.BrokenPipe); }
        self.left -= 1;
        const n: usize = if len < 2 { yield len; } else { yield 2; };
        self.out.push_bytes(slice_from_raw![u8](src, n));
        return core.Result.Ok(n);
    }
    pub fun flush(self: *mut Self) -> core.Result![(), io.IoError] { return core.Result.Ok(()); }
}

@[unsafe]
fun run() -> core.Result![i64, io.IoError] {
    var r = io.BufReader(Trickle.{ src: io.Cursor("one\r\ntwo\n\nlast".as_bytes()) }, 3);
    var line = String();
    var lines: i64 = 0;
    for r.read_line(line.&mut)? { lines += 1; line.push_str("|"); }
    if lines != 4 or line.as_str() != "one|two||last|" { return core.Result.Ok(1); }

    var cur = io.Cursor("abcdef".as_bytes());
    var br = io.BufReader(cur.&mut, 4);
    var got: i64 = 0;
    br.read_exact(got.&mut as *mut u8, 5)?;
    if got != 0x6564636261 or br.peek_byte()? != 102 or br.read_byte()? != 102 or br.read_byte()? != -1 { return core.Result.Ok(2); }
    match br.read_exact(got.&mut as *mut u8, 1) { core.Result.Ok(_) => { return core.Result.Ok(3); } core.Result.Err(_) => {} }

    var sink = collections.ByteBuf();
    {
        var w = io.BufWriter(Choppy.{ out: sink.&mut, left: 100 }, 8);
        w.write_str("hello ")?; w.write_str("wide world, ")?; w.write_str("bye")?;
    }
    if sink.as_str() != "hello wide world, bye" { return core.Result.Ok(4); }
    sink.clear();
    {
        var w = io.BufWriter(Choppy.{ out: sink.&mut, left: 2 }, 8);
        w.write_str("abcdef")?;
        match w.flush() { core.Result.Ok(_) => { return core.Result.Ok(5); } core.Result.Err(_) => {} }
        w.inner.left = 9;
        w.flush()?;
    }
    if sink.as_str() != "abcdef" { return core.Result.Ok(6); }

    {
        var f = fs.File.create("buf.txt")?;
        var w = io.BufWriter(f.&mut);
        w.write_str("via pointer")?;
        w.flush()?;
        f.seek(io.SeekFrom.Start(0))?;
        var back = io.BufReader(move f);
        line.clear();
        back.read_line(line.&mut)?;
        if line.as_str() != "via pointer" { return core.Result.Ok(7); }
    }
    return core.Result.Ok(0);
}
fun main() -> i64 { return match run() { core.Result.Ok(n) => n, core.Result.Err(_) => 99, }; }
)SL") == 0);
}

TEST_CASE("Enum methods and the Option and Result helpers move their payloads",
          "[driver][std][e2e][enum]")
{
    CHECK(run_std_program("slang_std_enum_methods_test", R"SL(import std.core;
import std.collections;

struct D { id: i64; log: *mut i64; fun drop(self: *mut Self) { self.log.* = self.log.* * 10 + self.id; } }

enum Shape {
    Dot,
    Box(i64, i64),

    pub fun area(self: *Self) -> i64 { return match self.* { Shape.Box(w, h) => w * h, Shape.Dot => 0, }; }
    fun unit() -> Self { return Shape.Box(1, 1); }
}

fun opt(x: i64) -> core.Option![i64] { return if x > 0 { yield core.Option![i64].Some(x); } else { yield core.Option![i64].None; }; }
fun res(x: i64) -> core.Result![i64, str] { if x > 0 { return core.Result.Ok(x); } return core.Result.Err("neg"); }

fun main() -> i64 {
    const b = Shape.Box(6, 7);
    if b.area() != 42 or Shape.Dot.area() != 0 or Shape.unit().area() != 1 { return 1; }
    if opt(3).unwrap_or(9) != 3 or opt(-3).unwrap_or(9) != 9 { return 2; }
    if opt(3).map(fun(x: i64) -> str { return "yes"; }).unwrap_or("no") != "yes" { return 3; }
    if opt(3).and_then(fun(x: i64) -> core.Option![i64] { return opt(x - 5); }).is_some() { return 4; }
    if opt(-1).ok_or("none").is_ok() or res(4).ok().unwrap_or(0) != 4 or res(-4).ok().is_some() { return 5; }
    if res(-4).map_err(fun(e: str) -> i64 { return e.len() as i64; }).is_ok() { return 6; }

    var log: i64 = 0;
    const l = log.&mut;
    {
        var v = collections.Vec![D]();
        v.push(D.{ id: 1, log: l });
        const kept = v.pop().unwrap_or(D.{ id: 2, log: l });
        if l.* != 2 or kept.id != 1 { return 7; }
        const other = v.pop().unwrap_or(D.{ id: 3, log: l });
        if l.* != 2 or other.id != 3 { return 8; }
        const some = core.Option![D].Some(D.{ id: 4, log: l });
        const r = (move some).ok_or(5);
        if r.is_err() { return 9; }
    }
    if l.* != 2431 { return 10; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Unit values can be passed, stored, and returned like any other",
          "[driver][std][e2e]")
{
    CHECK(run_std_program("slang_std_unit_test", R"SL(import std.core;
struct Pair![A, B] { a: A; b: B; }
fun id![T](x: T) -> T { return x; }
fun noop(x: (), n: i64) -> i64 { return n; }
fun f(ok: bool) -> core.Result![(), str] { if ok { return core.Result.Ok(()); } return core.Result.Err("e"); }
fun main() -> i64 {
    const u = id(());
    const p = Pair![(), i64].{ a: (), b: 4 };
    const t = ((), 3);
    const g: fun((), i64) -> i64 = noop;
    const h = fun(x: (), n: i64) -> i64 { return n; };
    f(false).unwrap_or(());
    if not f(true).ok().is_some() or f(false).ok().is_some() { return 1; }
    return p.b * 10000 + t.1 * 1000 + noop(u, 2) * 100 + g((), 1) * 10 + h((), 5) - 43215;
}
)SL") == 0);
}

TEST_CASE("std.json accepts and rejects the RFC 8259 grammar",
          "[driver][std][e2e][json]")
{
    CHECK(run_std_program("slang_std_json_parse_test", R"SL(import std.core;
import std.collections;
import std.io;
import std.json;

/// Hands out one byte per read, so every token crosses a buffer boundary.
struct Trickle {
    data: []u8;
    pos: usize;
    pub fun read(self: *mut Self, buf: *mut u8, len: usize) -> core.Result![usize, io.IoError] {
        if self.pos == self.data.len() or len == 0 { return core.Result.Ok(0); }
        buf.* = self.data[self.pos];
        self.pos += 1;
        return core.Result.Ok(1);
    }
}

fun kind_code(k: *json.JsonErrorKind) -> i64 {
    return match k.* {
        json.JsonErrorKind.UnexpectedChar => 1,
        json.JsonErrorKind.UnexpectedEof => 2,
        json.JsonErrorKind.InvalidLiteral => 3,
        json.JsonErrorKind.InvalidNumber => 4,
        json.JsonErrorKind.NumberOutOfRange => 5,
        json.JsonErrorKind.ControlChar => 6,
        json.JsonErrorKind.InvalidEscape => 7,
        json.JsonErrorKind.InvalidUtf8 => 8,
        json.JsonErrorKind.TooDeep => 9,
        json.JsonErrorKind.TrailingData => 10,
        json.JsonErrorKind.Io(_) => 12,
    };
}

fun encoded(r: core.Result![json.JsonValue, json.JsonError]) -> String {
    return match move r {
        core.Result.Ok(doc) => json.encode(doc.&).unwrap_or(String("encode failed")),
        core.Result.Err(_) => String("parse failed"),
    };
}

/// Parses `src` both ways and compares the compact output.
fun accepts(src: str, want: str) -> bool {
    return :r region {
        var slow = Trickle.{ data: src.as_bytes(), pos: 0 };
        const a = encoded(json.parse(src));
        const b = encoded(json.parse_reader(slow.&mut));
        const ok = a == want and b == want;
        if not ok { println(f"accept {src}: got {a} and {b}"); }
        yield :r ok;
    };
}

fun rejects(src: str, want: i64, at: usize) -> bool {
    return :r region {
        match json.parse(src) {
            core.Result.Ok(_) => { println(f"accepted {src}"); yield :r false; }
            core.Result.Err(e) => {
                const code = kind_code(e.kind.&);
                if code != want or e.pos != at { println(f"reject {src}: kind {code} at {e.pos}"); yield :r false; }
                yield :r true;
            }
        }
    };
}

@[unsafe]
fun raw_string(bytes: []u8) -> i64 {
    return :r region {
        match json.parse(str_from_raw(slice_ptr(bytes), bytes.len())) {
            core.Result.Ok(_) => { yield :r 0; }
            core.Result.Err(e) => { yield :r kind_code(e.kind.&); }
        }
    };
}

fun nested(depth: usize) -> i64 {
    var text = collections.ByteBuf(1024);
    for var i: usize = 0; i < depth; i += 1 { text.push_byte(91); }
    for var i: usize = 0; i < depth; i += 1 { text.push_byte(93); }
    return raw_string(text.as_bytes());
}

fun main() -> i64 {
    var ok = true;
    // Values and whitespace.
    ok = accepts("null", "null") and ok;
    ok = accepts(" \t\r\n true \n", "true") and ok;
    ok = accepts("false", "false") and ok;
    ok = accepts("[]", "[]") and ok;
    ok = accepts("{ }", "{}") and ok;
    ok = accepts("[ 1 , [ ] , { } ]", "[1,[],{}]") and ok;
    ok = accepts("{\"a\":{\"b\":[{}]}}", "{\"a\":{\"b\":[{}]}}") and ok;
    ok = accepts("{\"a\":1,\"a\":2}", "{\"a\":2}") and ok;
    ok = accepts("{\"\":0}", "{\"\":0}") and ok;
    // Numbers.
    ok = accepts("0", "0") and ok;
    ok = accepts("-0", "0") and ok;
    ok = accepts("-0.0", "-0.0") and ok;
    ok = accepts("1.5", "1.5") and ok;
    ok = accepts("1E3", "1000.0") and ok;
    ok = accepts("25e-1", "2.5") and ok;
    ok = accepts("0.1", "0.1") and ok;
    ok = accepts("1e-400", "0.0") and ok;
    ok = accepts("1.7976931348623157e308", "1.7976931348623157e+308") and ok;
    ok = accepts("9223372036854775807", "9223372036854775807") and ok;
    ok = accepts("-9223372036854775808", "-9223372036854775808") and ok;
    ok = accepts("9223372036854775808", "9223372036854775808") and ok;
    ok = accepts("-9223372036854775809", "-9223372036854775809") and ok;
    ok = accepts("[123456789012345678901234567890]", "[123456789012345678901234567890]") and ok;
    // Strings.
    ok = accepts("\"\"", "\"\"") and ok;
    ok = accepts("\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"", "\"\\\"\\\\/\\b\\f\\n\\r\\t\"") and ok;
    ok = accepts("\"\\u0041\\u00E9\\u20ac\\ud83d\\ude00\"", "\"Aé€😀\"") and ok;
    ok = accepts("\"\\u0000\\u001f\"", "\"\\u0000\\u001f\"") and ok;
    ok = accepts("\"é€😀\"", "\"é€😀\"") and ok;

    ok = rejects("", 2, 0) and ok;
    ok = rejects("  ", 2, 2) and ok;
    ok = rejects("[", 2, 1) and ok;
    ok = rejects("[1", 2, 2) and ok;
    ok = rejects("[1,", 2, 3) and ok;
    ok = rejects("[1,]", 1, 3) and ok;
    ok = rejects("[,1]", 1, 1) and ok;
    ok = rejects("[1 2]", 1, 3) and ok;
    ok = rejects("[1}", 1, 2) and ok;
    ok = rejects("]", 1, 0) and ok;
    ok = rejects("{\"a\"}", 1, 4) and ok;
    ok = rejects("{\"a\":}", 1, 5) and ok;
    ok = rejects("{\"a\":1,}", 1, 7) and ok;
    ok = rejects("{\"a\":1]", 1, 6) and ok;
    ok = rejects("{a:1}", 1, 1) and ok;
    ok = rejects("{1:1}", 1, 1) and ok;
    ok = rejects("1 2", 10, 2) and ok;
    ok = rejects("nulll", 10, 4) and ok;
    ok = rejects("[] []", 10, 3) and ok;
    ok = rejects("nul", 3, 3) and ok;
    ok = rejects("trux", 3, 3) and ok;
    ok = rejects("NaN", 1, 0) and ok;
    ok = rejects("01", 4, 2) and ok;
    ok = rejects("-01", 4, 3) and ok;
    ok = rejects("-", 4, 1) and ok;
    ok = rejects("1.", 4, 2) and ok;
    ok = rejects(".5", 1, 0) and ok;
    ok = rejects("+1", 1, 0) and ok;
    ok = rejects("1e", 4, 2) and ok;
    ok = rejects("1e+", 4, 3) and ok;
    ok = rejects("1e400", 5, 5) and ok;
    ok = rejects("-1e400", 5, 6) and ok;
    ok = rejects("\"abc", 2, 4) and ok;
    ok = rejects("\"a\nb\"", 6, 3) and ok;
    ok = rejects("\"\\x\"", 7, 3) and ok;
    ok = rejects("\"\\u12g4\"", 7, 6) and ok;
    ok = rejects("\"\\ud800\"", 7, 8) and ok;
    ok = rejects("\"\\udc00\"", 7, 7) and ok;
    ok = rejects("\"\\ud800\\u0041\"", 7, 13) and ok;
    if not ok { return 1; }

    // Malformed UTF-8: stray tail, overlong, surrogate, too large, cut short.
    const stray: [3]u8 = [34, 128, 34];
    const overlong: [4]u8 = [34, 192, 128, 34];
    const surrogate: [5]u8 = [34, 237, 160, 128, 34];
    const large: [6]u8 = [34, 244, 144, 128, 128, 34];
    const cut: [4]u8 = [34, 226, 130, 34];
    if raw_string(stray[..]) != 8 or raw_string(overlong[..]) != 8 or raw_string(surrogate[..]) != 8 { return 2; }
    if raw_string(large[..]) != 8 or raw_string(cut[..]) != 8 { return 3; }

    if nested(512) != 0 or nested(513) != 9 { return 4; }

    // Without a region the document owns its memory on the heap.
    const src = "{\"a\":[\"x\",{\"b\":\"y\"}],\"a2\":\"z\",\"a2\":\"w\"}";
    const doc = encoded(json.parse(src));
    if doc.len() != 30 { return 5; }
    match json.parse(src) {
        core.Result.Ok(d) => { if d.get("a2").is_none() or d.get("nope").is_some() { return 6; } }
        core.Result.Err(_) => { return 7; }
    }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std.json writes every derivable type and refuses invalid documents",
          "[driver][std][e2e][json]")
{
    CHECK(run_std_program("slang_std_json_write_test", R"SL(import std.core;
import std.collections;
import std.io;
import std.json;

struct Point { x: i64; y: f32; }
struct Temp {
    deg: i64;
    pub fun to_json![W: io.Writer](self: *Self, w: *mut json.JsonWriter![W]) -> core.Result![(), io.IoError] {
        return w.write(f"{self.deg}C");
    }
}
struct Node { name: str; kids: collections.Vec![Node]; }
struct All {
    s: str; b: bool; i: i8; u: u64; big: bigint; p: Point; t: Temp;
    some: core.Option![i64]; none: core.Option![i64];
    v: collections.Vec![Point]; m: collections.HashMap![str, i64];
    a: [2]i64; tup: (i64, str); unit: (); un: Union![i64, str];
}

/// Accepts two bytes per write and fails after `room` bytes.
struct Full {
    room: usize;
    pub fun write(self: *mut Self, buf: *u8, len: usize) -> core.Result![usize, io.IoError] {
        if self.room == 0 { return core.Result.Err(io.IoError.BrokenPipe); }
        self.room -= 1;
        return core.Result.Ok(if len > 1 { yield 2; } else { yield len; });
    }
    pub fun flush(self: *mut Self) -> core.Result![(), io.IoError] { return core.Result.Ok(()); }
}

fun same(got: str, want: str) -> bool {
    if got != want { println(f"got  {got}"); println(f"want {want}"); }
    return got == want;
}

fun enc![T](val: T) -> String { return json.encode(move val).unwrap_or(String("failed")); }

fun broken(r: core.Result![(), io.IoError]) -> bool {
    return match r {
        core.Result.Err(e) => match e { io.IoError.BrokenPipe => true, _ => false, },
        core.Result.Ok(_) => false,
    };
}

fun nan() -> f64 { const z: f64 = 0.0; return z / z; }

fun main() -> i64 {
    var ok = true;
    region {
        ok = same(enc(-9223372036854775807 - 1), "-9223372036854775808") and ok;
        ok = same(enc("q\"\\\n\u{1}"), "\"q\\\"\\\\\\n\\u0001\"") and ok;
        ok = same(enc((1, "two", 3.0, ())), "[1,\"two\",3.0,null]") and ok;
        ok = same(enc(.{ id: 7, ok: true }), "{\"id\":7,\"ok\":true}") and ok;

        var v = collections.Vec![Point]();
        v.push(Point.{ x: 1, y: 0.5 });
        v.push(Point.{ x: 2, y: -2.0 });
        var m = collections.HashMap![str, i64](4);
        m.insert("k", 9);
        const all = All.{
            s: "hi", b: false, i: -5, u: 18446744073709551615, big: 123456789012345678901234567890,
            p: Point.{ x: 3, y: 1.0 }, t: Temp.{ deg: 21 },
            some: core.Option![i64].Some(4), none: core.Option![i64].None,
            v: move v, m: move m, a: [5, 6], tup: (1, "z"), unit: (), un: "u",
        };
        ok = same(enc(all.&), "{\"s\":\"hi\",\"b\":false,\"i\":-5,\"u\":18446744073709551615,\"big\":123456789012345678901234567890,\"p\":{\"x\":3,\"y\":1.0},\"t\":\"21C\",\"some\":4,\"none\":null,\"v\":[{\"x\":1,\"y\":0.5},{\"x\":2,\"y\":-2.0}],\"m\":{\"k\":9},\"a\":[5,6],\"tup\":[1,\"z\"],\"unit\":null,\"un\":\"u\"}") and ok;

        var root = Node.{ name: "r", kids: collections.Vec![Node]() };
        root.kids.push(Node.{ name: "c", kids: collections.Vec![Node]() });
        ok = same(enc(root.&), "{\"name\":\"r\",\"kids\":[{\"name\":\"c\",\"kids\":[]}]}") and ok;
        ok = same(json.encode_pretty(root.&).unwrap_or(String("failed")), "{\n  \"name\": \"r\",\n  \"kids\": [\n    {\n      \"name\": \"c\",\n      \"kids\": []\n    }\n  ]\n}") and ok;

        if json.encode(nan()).is_ok() or json.encode((1.0, nan())).is_ok() { ok = false; }
    }
    if not ok { return 1; }
    // Encoding needs no region.
    if json.encode(1).is_err() { return 2; }

    // Calls that cannot lead to valid JSON fail.
    var out = io.MemWriter();
    var w = json.JsonWriter(out.&mut);
    if w.end_object().is_ok() or w.key("a").is_ok() { return 3; }
    _ = w.begin_object();
    if w.write_i64(1).is_ok() or w.end_array().is_ok() { return 4; }
    _ = w.key("a");
    if w.key("b").is_ok() or w.end_object().is_ok() { return 5; }
    _ = w.begin_array();
    _ = w.write_null();
    if w.key("c").is_ok() or w.end_object().is_ok() { return 6; }
    _ = w.end_array();
    _ = w.end_object();
    if w.write_null().is_ok() { return 7; }
    if not same(out.as_str(), "{\"a\":[null]}") { return 8; }

    // Nesting in the writer is unlimited.
    var deep = io.MemWriter();
    var dw = json.JsonWriter(deep.&mut);
    for var i = 0; i < 300; i += 1 { _ = dw.begin_array(); _ = dw.write_i64(i); }
    for var i = 0; i < 300; i += 1 { if dw.end_array().is_err() { return 9; } }
    if deep.as_str().len() != 600 + 299 + 10 + 180 + 600 { return 10; }

    // Short writes are continued and errors come back to the caller.
    var full = Full.{ room: 3 };
    if not broken(json.encode_writer(full.&mut, "abcdefgh")) { return 11; }
    var enough = Full.{ room: 6 };
    if json.encode_writer(enough.&mut, "abcdefgh").is_err() { return 12; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std.json streams files in both directions",
          "[driver][std][e2e][json]")
{
    CHECK(run_std_program("slang_std_json_stream_test", R"SL(import std.core;
import std.collections;
import std.fs;
import std.io;
import std.json;

struct Row { id: i64; name: str; tags: []str; }

fun write_rows(path: str, n: i64) -> core.Result![(), io.IoError] {
    var file = fs.File.create(path)?;
    var buf = io.BufWriter(file.&mut);
    var w = json.JsonWriter(buf.&mut);
    const tags = ["x", "long \"tag\""];
    w.begin_array()?;
    for var i = 0; i < n; i += 1 {
        w.write(Row.{ id: i, name: "row", tags: tags[..] })?;
    }
    w.end_array()?;
    return w.flush();
}

/// Sums the ids without building a document.
fun sum_ids(path: str) -> core.Result![i64, json.JsonError] {
    var file = fs.File.open(path).unwrap_or(fs.File.{ fd: -1 });
    var r = json.JsonReader(file.&mut, 2);
    var sum = 0;
    var next_is_id = false;
    for {
        match r.next_token()? {
            json.JsonToken.Key(k) => { next_is_id = k == "id"; }
            json.JsonToken.Int(n) => { if next_is_id { sum += n; } }
            json.JsonToken.Eof => { break; }
            _ => {}
        }
    }
    return core.Result.Ok(sum);
}

fun main() -> i64 {
    const path = "rows.json";
    if write_rows(path, 3000).is_err() { return 1; }
    // Arrays inside rows make this three levels deep.
    if sum_ids(path).is_ok() { return 2; }
    const total = :r region {
        var file = fs.File.open(path).unwrap_or(fs.File.{ fd: -1 });
        match json.parse_reader(file.&mut) {
            core.Result.Err(_) => { yield :r -1; }
            core.Result.Ok(doc) => {
                var sum = 0;
                for var i: usize = 0; doc.at(i).is_some(); i += 1 {
                    const row = doc.at(i).unwrap_or(doc.&);
                    const tag = row.get("tags").unwrap_or(row).at(1).unwrap_or(row).as_str().unwrap_or("");
                    if tag != "long \"tag\"" { yield :r -2; }
                    sum += row.get("id").unwrap_or(row).as_i64().unwrap_or(-1);
                }
                yield :r sum;
            }
        }
    };
    _ = fs.remove(path);
    if total != 2999 * 1500 { return 3; }
    return 0;
}
)SL") == 0);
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

TEST_CASE("Byte strings, repeated arrays, counted loops, and bigint bit operators",
          "[driver][e2e][language]")
{
    CHECK(run_std_program("slang_language_pieces_test", R"SL(fun sum(s: []u8) -> i64 {
    var total: i64 = 0;
    for b <- s { total += b as i64; }
    return total;
}
fun main() -> i32 {
    const raw = b"A\x00\xff";
    if raw.len() != 3 or sum(raw) != 320 { return 1; }

    var zeros = [0 as u8; 4096];
    zeros[4095] = 7;
    if zeros.len() != 4096 or sum(zeros) != 7 { return 2; }
    const sevens = [7; 3];
    if sevens.len() != 3 or sevens[0] + sevens[2] != 14 { return 3; }
    const empty = [1; 0];
    if empty.len() != 0 { return 4; }

    var seen: i64 = 0;
    for i <- 0..5 { seen = seen * 10 + i; }
    if seen != 1234 { return 5; }
    var n: u8 = 253;
    var count = 0;
    for i <- n..255 { count += i as i64; }
    if count != 507 { return 6; }
    for i <- 5..5 { return 7; }
    for i <- 3..-3 { return 8; }
    var last: i32 = 0;
    for i <- -2..2 { if i == 0 { continue; } last = i as i32; }
    if last != 1 { return 9; }

    var big: bigint = 1;
    var hundred: bigint = 100;
    var high = big << hundred;
    if high >> hundred != 1 or (high | 5) & 7 != 5 { return 10; }
    if (high ^ high) != 0 or ~big != -2 { return 11; }
    var minus: bigint = -9;
    var one: bigint = 1;
    if minus >> one != -5 { return 12; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Writes through []mut T reach the lent array",
          "[driver][e2e][language]")
{
    CHECK(run_std_program("slang_mut_slice_test", R"SL(import std.collections;

fun fill![T](s: []mut T, value: T) {
    for i <- 0..s.len() { s[i] = value; }
}

fun sum(s: []i64) -> i64 {
    var total = 0;
    for x <- s { total += x; }
    return total;
}

fun main() -> i32 {
    var a = [1, 2, 3, 4];
    fill(a[1..3], 10);
    if sum(a) != 25 { return 1; }
    fill(a, 2);
    if sum(a) != 8 { return 2; }

    var v = collections.Vec![i64].new();
    v.push(1);
    v.push(2);
    fill(v.as_mut_slice(), 7);
    if sum(v.as_slice()) != 14 { return 3; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Module constants keep their value and type",
          "[driver][e2e][language]")
{
    CHECK(run_std_program("slang_const_array_test", R"SL(const N = 4;
const T: [3]u32 = [1, 2, 0xFFFFFFFF];
const Z = [0 as u8; 4096];
const F: [N]f32 = [1, 2.5, 3, 4];
const W: [2]str = ["a", "bc"];
const E: [0]i64 = [];
const X: f64 = 1;
const R: bigrat = 3;
const G: bigfloat = 1.5;
const H: bigfloat = 2;

fun sum(s: []u32) -> i64 {
    var total: i64 = 0;
    for v <- s { total += v as i64; }
    return total;
}

fun first_two() -> []u32 { return T[0..2]; }

fun main() -> i32 {
    var i: usize = 2;
    if T[i] != 0xFFFFFFFF or T.len() != 3 { return 1; }
    if sum(T) != 3 + 0xFFFFFFFF or sum(T[1..]) != 2 + 0xFFFFFFFF { return 2; }
    if sum(first_two()) != 3 { return 3; }
    var copy = Z;
    copy[9] = 9;
    if copy[9] != 9 or Z[9] != 0 or Z.len() != 4096 { return 4; }
    if F[1] != 2.5 or F[0] != 1.0 or X != 1.0 { return 5; }
    if W[1] != "bc" or E.len() != 0 { return 6; }
    var sum_big = G + H;
    if sum_big != 3.5 or R != 3 { return 7; }
    return 0;
}
)SL") == 0);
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

TEST_CASE("Enums are written as JSON with their variant and value",
          "[driver][std][e2e][json]")
{
    CHECK(run_std_program("slang_enum_json_test", R"SL(import std.core;
import std.collections;
import std.io;
import std.json;

enum Shape {
    Dot,
    Circle(f64),
    Rect(i64, i64),
    Group(str, collections.Vec![Shape]),
}

enum Tagged![T] { One(T), Nothing }

fun written![T](val: T, want: str) -> bool {
    var out = io.MemWriter();
    match json.encode_writer(out.&mut, move val) {
        core.Result.Ok(_) => { return out.as_str() == want; }
        core.Result.Err(_) => { return false; }
    }
}

fun main() -> i32 {
    if not written(Shape.Dot, "{\"type\":\"Dot\"}") { return 1; }
    if not written(Shape.Circle(2.5), "{\"type\":\"Circle\",\"value\":2.5}") { return 2; }
    if not written(Shape.Rect(3, 4), "{\"type\":\"Rect\",\"value\":[3,4]}") { return 3; }
    var members = collections.Vec![Shape]();
    members.push(Shape.Dot);
    const group = Shape.Group("g", move members);
    const want = "{\"type\":\"Group\",\"value\":[\"g\",[{\"type\":\"Dot\"}]]}";
    if not written(group.&, want) or not written(group.&, want) { return 4; }
    if not written(Tagged![i64].One(7), "{\"type\":\"One\",\"value\":7}") { return 5; }
    if not written(Tagged![str].Nothing, "{\"type\":\"Nothing\"}") { return 6; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("A String owns its text and is lent as str", "[driver][e2e][string]")
{
    CHECK(run_std_program("slang_string_test", R"SL(import std.core;
import std.collections;

struct Person { name: String; age: i64; }

fun greet(name: str) -> i64 { return name.len() as i64; }
fun grow(s: *mut String) { s.push_str("!!"); }
fun tag(n: i64) -> String { return f"t{n}"; }
fun make(n: i64) -> String {
    var out = String("n=");
    out.push_str("x");
    for i <- 0..n { out.push_char('é'); }
    return out;
}

fun main() -> i32 {
    var s = String();
    if s.len() != 0 or s.as_str() != "" { return 1; }
    s.push_str("hello");
    s.push_char(' ');
    const twice = String(s);
    s.push_str(twice);
    if s != "hello hello " or "hello hello " != s { return 2; }
    grow(s.&mut);
    if s.len() != 14 or greet(s) != 14 or s.as_bytes()[13] != '!' as u8 { return 3; }
    const m = make(20);
    if m.len() != 43 { return 4; }
    var p = Person.{ name: String("ann"), age: 3 };
    p.name.push_str("a");
    if p.name != "anna" { return 5; }
    match s {
        "nope" => { return 6; }
        _ => {}
    }
    match p.name {
        "anna" => {}
        _ => { return 7; }
    }
    var names = collections.Vec![String]();
    names.push(String("a"));
    names.push(make(1));
    const moved = names.pop().unwrap_or(String());
    if moved.len() != 5 { return 8; }
    var table = collections.HashMap![str, i64]();
    _ = table.insert("key", 1);
    const k = String("key");
    if not table.contains(k) { return 9; }
    s.clear();
    if s.len() != 0 { return 10; }
    const made = make(3);
    const view: str = made;
    const tail = made.as_str()[1..];
    const bytes = made.as_bytes();
    if view.len() != 9 or tail.len() != 8 or bytes.len() != 9 { return 12; }
    var r = 0;
    region tmp {
        var inner = String("in region");
        for i <- 0..100 { inner.push_str("0123456789"); }
        r = inner.len() as i64;
    }
    if r != 1009 { return 11; }
    var built = f"a{1}";
    built.push_str(tag(2));
    if built != "a1t2" or greet(f"{built}!") != 5 { return 13; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std hands out owned Strings and keys maps by them",
          "[driver][std][e2e][string]")
{
    CHECK(run_std_program("slang_std_string_test", R"SL(import std.core;
import std.collections;
import std.env;
import std.fs;
import std.io;
import std.json;

@[unsafe]
fun main() -> i32 {
    var table = collections.HashMap![String, i64]();
    for i <- 0..40 { table.insert(f"key{i}", i); }
    table.insert(String("key7"), 70);
    if table.len() != 40 { return 1; }
    const seven = match table.get(String("key7")) { core.Option.Some(p) => p.*, core.Option.None => -1, };
    if seven != 70 { return 2; }
    _ = table.remove(String("key3"));
    if table.contains(String("key3")) { return 3; }
    const map_json = match json.encode(table.&) { core.Result.Ok(s) => move s, core.Result.Err(_) => String("x"), };
    if map_json.len() < 100 { return 12; }

    var names = collections.Vec![String]();
    names.push(String("b")); names.push(String("a")); names.push(String("c"));
    collections.sort![String](names.&mut);
    const first = names.pop().unwrap_or(String());
    if first != "c" { return 13; }

    if env.get("SLANG_DOES_NOT_EXIST").is_some() { return 4; }
    if env.get("PATH").is_none() { return 5; }
    const here = env.cwd().unwrap_or(String());
    if here.len() == 0 { return 6; }

    const good = "h\u{e9}\n";
    const bad: [3]u8 = [104, 255, 10];
    if fs.write_all("probe.txt", good.as_bytes()).is_err() { return 7; }
    const text = fs.read_text("probe.txt").unwrap_or(String());
    if text != good { return 8; }
    if fs.write_all("probe.txt", bad[..]).is_err() { return 9; }
    if fs.read_text("probe.txt").is_ok() { return 10; }
    var r = io.BufReader(io.Cursor(bad[..]));
    var line = String();
    if r.read_line(line.&mut).is_ok() or line.len() != 0 { return 11; }
    _ = fs.remove("probe.txt");
    return 0;
}
)SL") == 0);
}

TEST_CASE("Values moved out of a region block are copied out of it",
          "[driver][std][e2e][region]")
{
    CHECK(run_std_program("slang_relocate_test", R"SL(import std.core;
import std.collections;

struct Person { name: String; tags: collections.Vec![String]; }

fun person(i: i64) -> Person {
    region r {
        var tags = collections.Vec![String]();
        tags.push(f"tag{i}");
        return Person.{ name: f"p{i}", tags: move tags };
    }
}
fun check(p: *Person) -> bool {
    return p.name == "p7" and p.tags.len() == 1 and p.tags.as_slice()[0] == "tag7";
}
fun maybe(ok: bool) -> core.Result![i64, String] {
    if ok { return core.Result.Ok(1); }
    return core.Result.Err(String("bad thing"));
}
fun inner(out: *mut String) -> core.Result![i64, String] {
    region r {
        out.* = f"stored {1}";
        _ = maybe(false)?;
    }
    return core.Result.Ok(0);
}

fun main() -> i32 {
    var out = String();
    region r {
        const t = f"hello{5}";
        out = move t;
    }
    if out != "hello5" { return 1; }

    const s = region r { const t = f"hi{5}"; yield t; };
    if s != "hi5" { return 2; }

    const v = region r {
        var names = collections.Vec![String]();
        for i <- 0..20 { names.push(f"n{i}"); }
        var table = collections.HashMap![String, String]();
        for i <- 0..20 { table.insert(f"k{i}", f"v{i}"); }
        var q = collections.Deque![String]();
        q.push_back(f"q");
        yield (move names, move table, move q);
    };
    if v.0.len() != 20 or v.0.as_slice()[19] != "n19" { return 3; }
    const hit = v.1.get(String("k13")).unwrap_or(s.&);
    if hit.* != "v13" { return 4; }
    if v.2.len() != 1 { return 5; }

    const p = person(7);
    if not check(p.&) { return 6; }

    var held = String();
    match inner(held.&mut) {
        core.Result.Ok(_) => { return 7; }
        core.Result.Err(e) => { if e != "bad thing" { return 8; } }
    }
    if held != "stored 1" { return 9; }

    // Two levels out, and into the middle one.
    var top = String();
    region a {
        var middle = String();
        region b {
            middle = f"m{1}";
            top = f"t{2}";
        }
        if middle != "m1" { return 10; }
    }
    if top != "t2" { return 11; }

    // Heap containers holding region strings are walked too.
    const held_list = region r {
        var list = collections.Vec![String]@(region: active_region())();
        list.push(f"x{1}");
        const opt = core.Option![collections.Vec![String]].Some(move list);
        yield opt;
    };
    match held_list {
        core.Option.Some(l) => { if l.as_slice()[0] != "x1" { return 12; } }
        core.Option.None => { return 13; }
    }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Owned values build recursive types and leave regions",
          "[driver][std][e2e][region]")
{
    // A tree of Owned nodes is freed without leaks (LSan in debug builds),
    // and one built in a region is relocated when it is yielded out.
    CHECK(run_std_program("slang_owned_test", R"SL(import std.core;

struct Node {
    value: i64;
    name: String;
    left: core.Option![core.Owned![Node]];
    right: core.Option![core.Owned![Node]];
}

fun leaf(v: i64) -> Node {
    return Node.{ value: v, name: f"n{v}", left: core.Option![core.Owned![Node]].None, right: core.Option![core.Owned![Node]].None };
}

fun build(depth: i64, v: i64) -> Node {
    if depth == 0 { return leaf(v); }
    var n = leaf(v);
    n.left = core.Option![core.Owned![Node]].Some(core.Owned(build(depth - 1, v * 2)));
    n.right = core.Option![core.Owned![Node]].Some(core.Owned(build(depth - 1, v * 2 + 1)));
    return n;
}

fun sum(n: *Node) -> i64 {
    var total = n.value;
    match n.left { core.Option.Some(l) => { total += sum(l.get()); } core.Option.None => {} }
    match n.right { core.Option.Some(r) => { total += sum(r.get()); } core.Option.None => {} }
    return total;
}

fun main() -> i32 {
    const t = build(6, 1);
    if sum(t.&) != 8128 { return 1; }
    // Built in a region, then moved out of it.
    const kept = region r { const inner = build(4, 1); yield inner; };
    if sum(kept.&) != 496 { return 2; }
    var box = core.Owned(leaf(5));
    const old = box.replace(leaf(9));
    if old.value != 5 or box.get().value != 9 or box.get().name != "n9" { return 3; }
    const moved = move box;
    if moved.get().value != 9 { return 4; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Coroutines share values that change through Mutex and atomics",
          "[driver][std][e2e][borrow]")
{
    // Both share the counter as a *T; lock() and fetch_add take *Self.
    CHECK(run_std_program("slang_share_test", R"SL(import std.core;
import std.sync;

fun add_locked(m: *sync.Mutex![i64], n: i64) {
    for i <- 0..n {
        var g = m.lock();
        g.get_mut().* += 1;
    }
}

fun add_atomic(a: *sync.AtomicI64, n: i64) {
    for i <- 0..n { _ = a.fetch_add(1); }
}

fun main() -> i32 {
    const m = sync.Mutex![i64](0);
    const a = cor add_locked(m.&, 100000);
    const b = cor add_locked(m.&, 100000);
    wait a;
    wait b;
    const total = m.lock().get().*;
    if total != 200000 { return 1; }
    const n = sync.AtomicI64(0);
    const c = cor add_atomic(n.&, 100000);
    const d = cor add_atomic(n.&, 100000);
    wait c;
    wait d;
    if n.load() != 200000 { return 2; }
    return 0;
}
)SL") == 0);

    // A cell or Rc belongs to the coroutine that made it.
    const std::string bump = "import std.core;\n"
                             "fun bump(c: *core.Cell![i64]) { c.set(c.get() + 1); }\n";
    CHECK(std_errors("slang_cell_cor_test",
                     bump + "fun main() { const c = core.Cell(0); "
                            "const t = cor bump(c.&); wait t; }")
              .find("S0043") != std::string::npos);
    CHECK(std_errors("slang_rc_chan_test",
                     "import std.core;\nfun main() { const ch = Chan![core.Rc![i64]](1); "
                     "ch <- core.Rc![i64](1); }")
              .find("S0043") != std::string::npos);
}

TEST_CASE("Graphs live in a region and may point at each other",
          "[driver][std][e2e][region][borrow]")
{
    CHECK(run_std_program("slang_ring_test", R"SL(import std.core;

struct Node {
    value: i64;
    next: core.Cell![core.Option![*Node]];
}

fun ring(r: *mut Region) -> *Node {
    const a = r.alloc(Node.{ value: 1, next: core.Cell(core.Option![*Node].None) });
    const b = r.alloc(Node.{ value: 2, next: core.Cell(core.Option![*Node].Some(a)) });
    a.next.set(core.Option![*Node].Some(b));
    return a;
}

struct Named { name: String; }

fun main() -> i32 {
    var total: i64 = 0;
    region r {
        const a = ring(r);
        var at = a;
        for i <- 0..4 {
            total += at.value;
            match at.next.get() {
                core.Option.Some(n) => { at = n; }
                core.Option.None => { return 1; }
            }
        }
        // Values with destructors are destroyed with the region.
        const n = r.alloc(Named.{ name: f"node{total}" });
        if n.name != "node6" { return 2; }
    }
    if total != 6 { return 3; }
    // A stored pool reuses its memory; heap values moved in are freed with
    // each use (LSan reports them otherwise).
    var pool = Region.new();
    for i <- 0..50 {
        region r(from: pool.&mut) {
            const s = String("on the heap");
            const n = r.alloc(Named.{ name: move s });
            if n.name.len() != 11 { return 4; }
        }
    }
    return 0;
}
)SL") == 0);
}

TEST_CASE("A RefCell lends its value and checks the lending while running",
          "[driver][std][e2e][borrow]")
{
    CHECK(run_std_program("slang_refcell_test", R"SL(import std.core;
import std.collections;

struct Node {
    value: i64;
    near: core.RefCell![collections.Vec![*Node]];
}

fun main() -> i32 {
    region r {
        const a = r.alloc(Node.{ value: 1, near: core.RefCell(collections.Vec![*Node]()) });
        const b = r.alloc(Node.{ value: 2, near: core.RefCell(collections.Vec![*Node]()) });
        a.near.borrow_mut().get_mut().push(b);
        b.near.borrow_mut().get_mut().push(a);
        var sum: i64 = 0;
        const g = a.near.borrow();
        for n <- g.get().as_slice() { sum += n.value; }
        const h = a.near.borrow();
        if sum != 2 or h.get().len() != 1 { return 1; }
    }
    return 0;
}
)SL") == 0);
    // Writing while a reader still holds its guard stops the program
    // (RT0013); the shell reports SIGABRT as 134.
    CHECK(run_std_program("slang_refcell_conflict_test", R"SL(import std.core;
fun main() -> i32 {
    const c = core.RefCell(1);
    const r = c.borrow();
    var w = c.borrow_mut();
    w.get_mut().* = 2;
    return r.get().* as i32;
}
)SL") == 134);
}

TEST_CASE("A container cannot change while a pointer into it is used",
          "[driver][std][borrow]")
{
    const std::string head = "import std.core;\nimport std.collections;\n"
                             "fun main() -> i64 { var v = collections.Vec![i64](); "
                             "v.push(1); ";
    const auto first = [](const std::string& use) {
        return "match v.get(0) { core.Option.Some(p) => { " + use +
               " } core.Option.None => {} } return 0; }";
    };
    // push may move the elements, so p would point at freed memory.
    CHECK(std_errors("slang_vec_get_push_test",
                     head + "const g = v.get(0); v.push(2); " +
                         "match g { core.Option.Some(p) => { return p.*; } "
                         "core.Option.None => {} } return 0; }")
              .find("S0042") != std::string::npos);
    CHECK(run_std_program("slang_vec_get_ok_test",
                          head + first("return p.* - 1;")) == 0);
}

TEST_CASE("A stored Region is reused by every block that activates it",
          "[driver][std][e2e][region]")
{
    namespace fs = std::filesystem;
    const fs::path std_dir = SLANG_SOURCE_STD_DIR;

    // Builds and runs the program with `rounds` requests; returns how many
    // slabs regions took from the pool or the system.
    const auto slabs_for = [&](int rounds) -> long {
        const fs::path tmp =
            fs::temp_directory_path() / std::format("slang_pool_{}", rounds);
        std::error_code ec;
        fs::remove_all(tmp, ec);
        fs::create_directories(tmp, ec);
        std::ofstream(tmp / "main.sl") << std::format(R"SL(import std.core;
import std.collections;
import std.json;

struct Conn {{ pool: Region; served: i64; }}

fun make_pool() -> Region {{ return Region.with_capacity(4096); }}

fun serve(c: *mut Conn, body: str) -> i64 {{
    return region r(from: c.pool.&mut) {{
        const doc = json.parse@(region: r)(body).unwrap_or(json.JsonValue.Null);
        var names = collections.Vec![String]();
        for i <- 0..50 {{ names.push(f"n{{i}}"); }}
        c.served += 1;
        yield doc.get("id").unwrap_or(doc.&).as_i64().unwrap_or(-1) + names.len() as i64;
    }};
}}

fun main() -> i32 {{
    var conn = Conn.{{ pool: make_pool(), served: 0 }};
    var total: i64 = 0;
    for i <- 0..{0} {{
        total += serve(conn.&mut, "{{\"id\": 7, \"tags\": [\"a\", \"b\", \"c\"]}}");
    }}
    // The pool leaves this function with the connection.
    const moved = move conn;
    if total != {0} * 57 or moved.served != {0} {{ return 1; }}
    return 0;
}}
)SL", rounds);
        DriverOptions opts;
        opts.build_exe = true;
        opts.dump_tokens = false;
        opts.profile_region = true;
        opts.std_path = std_dir.string();
        opts.output_path = (tmp / "program").string();
        opts.input_files = {(tmp / "main.sl").string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        REQUIRE(driver.run(in, out, err) == 0);
        const fs::path prof = tmp / "prof.json";
        const std::string cmd = "SLANG_PROFILE_OUT=\"" + prof.string() +
                                "\" \"" + (tmp / "program").string() + "\"";
        const int rc = std::system(cmd.c_str());
        CHECK(WIFEXITED(rc));
        CHECK(WEXITSTATUS(rc) == 0);
        std::ifstream ifs(prof);
        const std::string json((std::istreambuf_iterator<char>(ifs)),
                               std::istreambuf_iterator<char>());
        const auto at = json.find("\"region_slabs\": ");
        REQUIRE(at != std::string::npos);
        return std::stol(json.substr(at + 16));
    };
    const long few = slabs_for(3);
    CHECK(few > 0);
    CHECK(slabs_for(500) == few);
}
