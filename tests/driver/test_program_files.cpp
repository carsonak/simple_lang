/// @file
/// @brief Which files make up a program, and how the commands find it.

#include "../support/temp_dir.hpp"
#include "program_files.hpp"

#include "slang/driver/driver.hpp"
#include "slang/module/module_graph.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;
using namespace slang::driver;

namespace {

/// @brief A folder with source files, removed at the end.
class Folder {
public:
  /// @brief Makes an empty folder.
  /// @param name What its name starts with.
  explicit Folder(const std::string& name) : path_(slang::test_support::unique_temp_dir(name)) {
    std::error_code ec;
    fs::remove_all(path_, ec);
    fs::create_directories(path_);
  }

  ~Folder() {
    std::error_code ec;
    fs::remove_all(path_, ec);
  }

  Folder(const Folder&) = delete;
  Folder& operator=(const Folder&) = delete;

  /// @brief Writes a file.
  /// @param name Its path in the folder.
  /// @param text Its content.
  void write(const std::string& name, const std::string& text) const {
    fs::create_directories((path_ / name).parent_path());
    std::ofstream(path_ / name) << text;
  }

  /// @brief Names something in the folder.
  /// @param name Its path in the folder.
  /// @return The whole path.
  [[nodiscard]] std::string at(const std::string& name) const {
    return (path_ / name).string();
  }

  /// @brief Returns the folder.
  [[nodiscard]] const fs::path& path() const {
    return path_;
  }

private:
  fs::path path_;
};

/// @brief What a command left behind.
struct Outcome {
  int status = 0;  ///< Exit status.
  std::string err; ///< Standard error.
};

/// @brief Runs a command in a folder.
/// @param command Command to run.
/// @param where Current directory meanwhile.
/// @param files Its arguments.
/// @param alone Whether `--alone` is given.
/// @return Its status and errors.
Outcome run_in(Command command, const fs::path& where, std::vector<std::string> files,
               bool alone = false) {
  DriverOptions opts;
  opts.command = command;
  opts.input_files = std::move(files);
  opts.alone = alone;
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  const fs::path before = fs::current_path();
  fs::current_path(where);
  const int status = driver.run(in, out, err);
  fs::current_path(before);
  return {.status = status, .err = err.str()};
}

} // namespace

TEST_CASE("A program is a file with a function main outside of any type", "[driver][program]") {
  CHECK(declares_main("fun main() {}"));
  CHECK(declares_main("import std.io;\nstruct S { x: i64; }\n@[inline]\npub fun main() -> i32 {"));
  CHECK_FALSE(declares_main(""));
  CHECK_FALSE(declares_main("// fun main() {}\nconst S = \"fun main() {}\";"));
  CHECK_FALSE(declares_main("fun main_loop() {}"));
  CHECK_FALSE(declares_main("struct S { fun main(self: Self) {} }"));
  CHECK_FALSE(declares_main("fun f() { main(); }"));
}

TEST_CASE("Files without a main belong to every program of the folder", "[driver][program]") {
  const Folder folder("slang_program_files");
  folder.write("a.sl", "fun main() { shared(); }");
  folder.write("b.sl", "fun main() { only_for_b(); }");
  folder.write("shared.sl", "fun shared() {}");
  folder.write("shared_test.sl", "@[test] fun t() { only_for_tests(); }");
  folder.write("notes.txt", "fun main() {}");
  folder.write("deeper/c.sl", "fun main() {}");

  const ProgramFiles beside = files_beside(folder.at("a.sl"));
  CHECK(beside.shared == std::vector<fs::path>{folder.at("shared.sl")});
  CHECK(beside.names_elsewhere ==
        std::vector<std::string>{"main", "only_for_b", "only_for_tests", "t", "test"});
  CHECK(programs_in(folder.path()).value() ==
        std::vector<fs::path>{folder.at("a.sl"), folder.at("b.sl")});
  CHECK(only_program_in(folder.path()).error().contains("'a.sl', 'b.sl'"));
  CHECK(only_program_in(folder.at("deeper")).value() == folder.at("deeper/c.sl"));
}

TEST_CASE("run takes a file, a folder, or the entry of the project", "[driver][program]") {
  const Folder folder("slang_program_run");
  folder.write("slang.toml", "[package]\nname = \"demo\"\n");
  folder.write("one/start.sl", "fun main() -> i32 { return number(); }");
  folder.write("one/number.sl", "fun number() -> i32 { return 3; }");
  folder.write("two/a.sl", "fun main() -> i32 { return 4; }");
  folder.write("two/b.sl", "fun main() -> i32 { return 5; }");

  CHECK(run_in(Command::Run, folder.path(), {"one/start.sl"}).status == 3);
  CHECK(run_in(Command::Run, folder.path() / "one", {"start.sl"}).status == 3);
  CHECK(run_in(Command::Run, folder.path(), {"one"}).status == 3);
  CHECK(run_in(Command::Run, folder.path(), {"two/b.sl"}).status == 5);
  CHECK(run_in(Command::Run, folder.path(), {"two"}).err.contains("2 programs"));
  // Neither the folder of slang.toml nor `src` has a program.
  CHECK(run_in(Command::Run, folder.path(), {}).status == 1);

  SECTION("entry names a file") {
    folder.write("slang.toml", "[package]\nname = \"demo\"\nentry = \"two/a.sl\"\n");
    CHECK(run_in(Command::Run, folder.path(), {}).status == 4);
    CHECK(run_in(Command::Run, folder.path() / "one", {}).status == 4);
  }

  SECTION("entry names a folder") {
    folder.write("slang.toml", "[package]\nname = \"demo\"\nentry = \"one\"\n");
    CHECK(run_in(Command::Run, folder.path(), {}).status == 3);
  }

  SECTION("without entry, the folder of slang.toml is used, or src") {
    folder.write("main.sl", "fun main() -> i32 { return 6; }");
    CHECK(run_in(Command::Run, folder.path(), {}).status == 6);
    folder.write("src/app.sl", "fun main() -> i32 { return 7; }");
    CHECK(run_in(Command::Run, folder.path(), {}).status == 7);
  }

  SECTION("--alone leaves out the rest of the folder") {
    CHECK(run_in(Command::Run, folder.path(), {"one/start.sl"}, true).status == 1);
    CHECK(run_in(Command::Run, folder.path(), {"two/a.sl"}, true).status == 4);
  }
}

TEST_CASE("check covers every program of a folder, or the folder as a module",
          "[driver][program]") {
  const Folder folder("slang_program_check");
  folder.write("app/a.sl", "fun main() { println(shared()); }");
  folder.write("app/b.sl", "fun main() { println(missing()); println(shared()); }");
  folder.write("app/shared.sl", "fun shared() -> i64 { return 1; }");
  folder.write("lib/half.sl", "pub fun half() -> i64 { return other(); }");
  folder.write("lib/other.sl", "fun other() -> i64 { return 1; }");

  const Outcome all = run_in(Command::Check, folder.path(), {"app"});
  CHECK(all.status == 1);
  CHECK(all.err.contains("missing"));
  CHECK(run_in(Command::Check, folder.path(), {"app/a.sl"}).status == 0);
  CHECK(run_in(Command::Check, folder.path(), {"lib"}).status == 0);
  CHECK(run_in(Command::Check, folder.path(), {"lib/half.sl", "lib/other.sl"}).status == 0);

  // An error in a shared file is reported once for a module, and names its file.
  folder.write("lib/other.sl", "fun other() -> i64 { return \"text\"; }");
  const Outcome wrong = run_in(Command::Check, folder.path(), {"lib/half.sl", "lib/other.sl"});
  CHECK(wrong.status == 1);
  const auto first = wrong.err.find("other.sl:1");
  REQUIRE(first != std::string::npos);
  CHECK(wrong.err.find("error[", wrong.err.find("error[") + 1) == std::string::npos);
}

TEST_CASE("A name that another program of the folder uses is not unused", "[driver][program]") {
  const Folder folder("slang_program_unused");
  folder.write("a.sl", "fun main() {}");
  folder.write("b.sl", "fun main() { for_b(); }");
  folder.write("shared.sl", "fun for_b() {}\n");
  CHECK(run_in(Command::Check, folder.path(), {"a.sl"}).err.empty());

  folder.write("shared.sl", "fun for_b() {}\nfun for_nobody() {}\n");
  const Outcome unused = run_in(Command::Check, folder.path(), {"a.sl"});
  CHECK(unused.err.contains("'for_nobody'"));
  CHECK_FALSE(unused.err.contains("'for_b'"));
}

TEST_CASE("An entry that names a file still finds the modules beside it", "[driver][program]") {
  const Folder folder("slang_program_entry");
  folder.write("slang.toml", "[package]\nname = \"demo\"\nentry = \"app/start.sl\"\n");
  folder.write("app/start.sl", "import util;\nfun main() -> i32 { return util.seven(); }\n");
  folder.write("app/util/util.sl", "pub fun seven() -> i32 { return 7; }\n");
  CHECK(run_in(Command::Run, folder.path(), {}).status == 7);

  slang::module::ModuleSearchConfig cfg;
  cfg.project_root = folder.path();
  cfg.manifest.entry = "app/start.sl";
  CHECK(slang::module::entry_of(cfg) == folder.path() / "app/start.sl");
  CHECK(slang::module::resolve_import_directory("util", cfg).value() == folder.path() / "app/util");
}
