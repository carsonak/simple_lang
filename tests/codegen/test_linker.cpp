/// @file
/// @brief The command that links a program, for this machine and for other systems.

#include "../support/temp_dir.hpp"

#include "slang/codegen/linker.hpp"
#include "slang/support/process.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

using slang::codegen::link_executable;
using slang::codegen::linker_command;
using slang::codegen::LinkRequest;
using slang::codegen::Sanitizer;

namespace {

/// @brief Tells whether a command has an argument.
bool has(const std::vector<std::string>& command, std::string_view argument) {
  return std::ranges::contains(command, argument);
}

/// @brief Sets `PATH` for one test and puts the old one back.
class PathForTest {
public:
  explicit PathForTest(const std::string& path) {
    if (const char* old = std::getenv("PATH"))
      old_ = old;
    ::setenv("PATH", path.c_str(), 1);
  }

  ~PathForTest() {
    ::setenv("PATH", old_.c_str(), 1);
  }

  PathForTest(const PathForTest&) = delete;
  PathForTest& operator=(const PathForTest&) = delete;

private:
  std::string old_;
};

} // namespace

TEST_CASE("linker: only a compiler for many systems is told which one", "[codegen][link]") {
  LinkRequest request{.objects = {"a.o", "b.o"}, .runtime = {"rt.a"}, .output = "program"};
  const auto here = linker_command(request);
  REQUIRE(here.has_value());
  CHECK(std::ranges::none_of(*here, [](const auto& arg) { return arg.starts_with("--target="); }));
  // An archive only gives what the files before it miss.
  const auto place = [&](std::string_view arg) {
    return std::ranges::find(*here, arg);
  };
  CHECK(place("a.o") < place("rt.a"));
  CHECK(place("b.o") < place("rt.a"));
  CHECK(place("rt.a") < here->end());

  request.target = "aarch64-linux-gnu";
  for (const char* const clang : {"clang++", "/opt/llvm/bin/clang++-21"}) {
    request.linker = clang;
    const auto command = linker_command(request);
    REQUIRE(command.has_value());
    CHECK(command->front() == clang);
    CHECK(has(*command, "--target=aarch64-linux-gnu"));
  }
  request.linker = "aarch64-linux-gnu-g++";
  const auto gcc = linker_command(request);
  REQUIRE(gcc.has_value());
  CHECK(gcc->front() == "aarch64-linux-gnu-g++");
  CHECK_FALSE(has(*gcc, "--target=aarch64-linux-gnu"));
}

TEST_CASE("linker: sanitizers and symbols follow the request", "[codegen][link]") {
  LinkRequest request{.objects = {"a.o"}, .runtime = {"rt.a"}, .output = "program"};
  request.target = "aarch64-linux-gnu";
  request.linker = "clang++";
  const auto plain = linker_command(request);
  REQUIRE(plain.has_value());
  // How this compiler was built says nothing about the runtime of another system.
  CHECK(std::ranges::none_of(*plain, [](const auto& a) { return a.starts_with("-fsanitize"); }));
  CHECK_FALSE(has(*plain, "-s"));

  request.sanitizer = Sanitizer::Address;
  request.strip = true;
  const auto checked = linker_command(request);
  REQUIRE(checked.has_value());
  CHECK(has(*checked, "-fsanitize=address"));
  CHECK(has(*checked, "-s"));
}

TEST_CASE("linker: without a compiler for the system, the message says what helps",
          "[codegen][link]") {
  const fs::path empty = slang::test_support::unique_temp_dir("slang_linker_path_test");
  std::error_code ec;
  fs::create_directories(empty);
  {
    const PathForTest path(empty.string());
    LinkRequest request{.objects = {"a.o"}, .runtime = {}, .output = "program"};
    request.target = "aarch64-linux-gnu";
    const auto missing = linker_command(request);
    REQUIRE_FALSE(missing.has_value());
    CHECK(missing.error().contains("aarch64-linux-gnu"));
    CHECK(missing.error().contains("--linker"));
    request.linker = "aarch64-linux-gnu-g++";
    CHECK(linker_command(request).has_value());
  }
  fs::remove_all(empty, ec);
}

TEST_CASE("linker: a named system is linked by the compiler that was found", "[codegen][link]") {
#if defined(__x86_64__)
  const std::string here = "x86_64-linux-gnu";
#else
  const std::string here = "aarch64-linux-gnu";
#endif
  LinkRequest request{.objects = {}, .runtime = {}, .output = "program"};
  request.target = here;
  const auto command = linker_command(request);
  if (!command)
    SKIP(command.error());

  const fs::path dir = slang::test_support::unique_temp_dir("slang_linker_test");
  std::error_code ec;
  fs::create_directories(dir);
  std::ofstream(dir / "main.cpp") << "int main() { return 7; }\n";
  const auto compiled = slang::support::run_process(
      {.args = {command->front(), "--target=" + here, "-c", (dir / "main.cpp").string(), "-o",
                (dir / "main.o").string()}});
  REQUIRE(compiled.has_value());
  REQUIRE(compiled->succeeded());
  request.objects = {dir / "main.o"};
  request.output = dir / "program";
  const auto linked = link_executable(request);
  INFO((linked ? std::string() : linked.error()));
  REQUIRE(linked.has_value());
  const auto ran = slang::support::run_process({.args = {(dir / "program").string()}});
  REQUIRE(ran.has_value());
  CHECK(ran->status == 7);

  request.objects = {dir / "missing.o"};
  CHECK_FALSE(link_executable(request).has_value());
  fs::remove_all(dir, ec);
}
