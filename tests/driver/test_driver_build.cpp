/// @file
/// @brief Tests of programs built from several files: imports, objects, linking, debug information,
///        and the project around the entry file.

#include "../support/temp_dir.hpp"
#include "std_program.hpp"

#include "slang/codegen/linker.hpp"
#include "slang/driver/driver.hpp"
#include "slang/driver/repl.hpp"
#include "slang/support/logger.hpp"
#include "slang/support/process.hpp"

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

using namespace slang::driver;
using namespace slang::support;

TEST_CASE("Multi-module imports via slang.toml/slang.lock and AOT slangc build work E2E",
          "[driver][module][build]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_aot_multimod_test");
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
    f << "version = 1\n\n[[package]]\nname = \"extpkg\"\nversion = \"0.1.0\"\nroot = "
         "\".slang/vendor/extpkg/src\"\ndeps = []\n";
  }
  {
    std::ofstream f(tmp / "app/math/ops.sl");
    f << "pub struct Vec2 { x: i64; y: i64; pub fun new(x: i64, y: i64) -> Self { return Vec2.{ x: "
         "x, y: y }; } }\n"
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
          "[driver][module][build]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_object_test");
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
  std::ofstream(tmp / "main.sl") << "import greeting;\n"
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
  const fs::path libraries = fs::read_symlink("/proc/self/exe").parent_path() / "../lib";
  const auto linked = slang::codegen::link_executable(
      {.objects = {tmp / "demo.o"},
       .runtime = {libraries / "runtime/libslang_rt.a", libraries / "bigint/libslang_bigint.a"},
       .output = tmp / "linked"});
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

TEST_CASE("An object links only with the runtime for its sanitizer", "[driver][build]") {
  namespace fs = std::filesystem;
  using slang::codegen::Sanitizer;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_fitting_runtime_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp);
  std::ofstream(tmp / "main.sl") << "fun main() { println(\"hello\"); }\n";
  const fs::path libraries = fs::read_symlink("/proc/self/exe").parent_path() / "../lib";

  struct Kind {
    Sanitizer sanitizer;
    const char* mark;
    std::vector<fs::path> archives;
  };

  const std::vector<Kind> kinds{
      {Sanitizer::None,
       "slang_rt_built_without_sanitizer",
       {libraries / "runtime/libslang_rt.a", libraries / "bigint/libslang_bigint.a"}},
      {Sanitizer::Address, "slang_rt_built_with_asan", {libraries / "runtime/libslang_rt_asan.a"}},
      {Sanitizer::Thread, "slang_rt_built_with_race", {libraries / "runtime/libslang_rt_tsan.a"}},
  };
  for (const Kind& object : kinds) {
    DriverOptions opts;
    opts.command = Command::Build;
    opts.emit = Emit::Obj;
    opts.sanitizer = object.sanitizer;
    opts.output_path = (tmp / "main.o").string();
    opts.input_files = {(tmp / "main.sl").string()};
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    REQUIRE(Driver(opts).run(in, out, err) == 0);
    for (const Kind& runtime : kinds) {
      INFO(object.mark << " with " << runtime.mark);
      const auto linked = slang::codegen::link_executable({.objects = {tmp / "main.o"},
                                                           .runtime = runtime.archives,
                                                           .output = tmp / "main",
                                                           .sanitizer = object.sanitizer});
      INFO((linked ? std::string() : linked.error()));
      const bool fits = object.sanitizer == runtime.sanitizer;
      CHECK(linked.has_value() == fits);
      if (!linked)
        CHECK(linked.error().contains(object.mark));
    }
  }
  fs::remove_all(tmp, ec);
}

TEST_CASE("Executables are linked without a shell, so any path works", "[driver][link]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_link_path_test");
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

TEST_CASE("DWARF -g, --frame-pointers, --count, and --instrument-functions work E2E",
          "[driver][codegen][profile][dwarf]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_phase2_telemetry_test");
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

  // 2. Build native AOT binary with -g --frame-pointers --count --instrument-functions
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

    const std::string cmd = "SLANG_PROFILE_OUT=\"" + prof_out.string() + "\" SLANG_TRACE_OUT=\"" +
                            trace_out.string() + "\" \"" + exe_out.string() + "\"";
    const int rc = std::system(cmd.c_str());
    CHECK(WIFEXITED(rc));
    // "v=0".."v=2" have len 3, secret(3)=4, 3 * 4 = 12
    CHECK(WEXITSTATUS(rc) == 12);

    REQUIRE(fs::exists(prof_out));
    REQUIRE(fs::exists(trace_out));

    auto read_all = [](const fs::path& p) {
      std::ifstream ifs(p);
      return std::string(std::istreambuf_iterator<char>(ifs), std::istreambuf_iterator<char>());
    };
    const std::string prof_json = read_all(prof_out);
    CHECK(prof_json.find("\"region_creates\": 3") != std::string::npos);
    CHECK(prof_json.find("\"region_drops\": 3") != std::string::npos);
    CHECK(prof_json.find("\"alloc_count\": 0") == std::string::npos);

    const std::string trace_json = read_all(trace_out);
    CHECK(trace_json.find("\"name\": \"work\", \"calls\": 3") != std::string::npos);
    CHECK(trace_json.find("\"secret\"") == std::string::npos);
  }

  fs::remove_all(tmp, ec);
}

TEST_CASE("Errors in an imported module name its file", "[driver][diag]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_import_error_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "util", ec);
  std::ofstream(tmp / "util/util.sl") << "\n\npub fun broken() -> i64 { return nope; }\n";
  std::ofstream(tmp / "main.sl") << "import util;\nfun main() -> i64 { return util.broken(); }\n";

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

TEST_CASE("An entry file named without a directory finds its modules", "[driver][e2e][modules]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_bare_entry_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "tables", ec);
  // `B` and `C` name constants of their own module.
  std::ofstream(tmp / "tables/tables.sl") << "const A = 2;\npub const B = A + 1;\n"
                                             "pub const C: [B]u8 = [7 as u8; B];\n";
  std::ofstream(tmp / "main.sl") << "import tables;\nfun main() -> i32 {\n"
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

TEST_CASE("build without a file builds the project around it", "[driver][e2e][modules]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_project_build_test");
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

  std::ofstream(tmp / "slang.toml") << "[package]\nname = \"demo\"\nentry = \"app\"\n";
  CHECK(build(tmp) == 1); // no app/main.sl
  std::ofstream(tmp / "app/main.sl")
      << "import util;\nfun main() -> i32 { return util.seven(); }\n";
  std::ofstream(tmp / "app/util/util.sl") << "pub fun seven() -> i32 { return 7; }\n";
  CHECK(build(tmp) == 0);
  CHECK(build(tmp / "app/util") == 0);
  const int rc = std::system((tmp / "program").string().c_str());
  CHECK(WIFEXITED(rc));
  CHECK(WEXITSTATUS(rc) == 7);
  fs::remove_all(tmp, ec);
}

TEST_CASE("Imports that cannot be loaded are reported where they stand",
          "[driver][modules][diag]") {
  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_bad_import_test");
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
