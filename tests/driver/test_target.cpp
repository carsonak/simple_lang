/// @file
/// @brief `--target`: which system compiled code is made for.

#include "../support/temp_dir.hpp"
#include "parsed_options.hpp"
#include "processors.hpp"

#include "slang/driver/driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <system_error>

using slang::driver::Command;
using slang::driver::DriverOptions;
using slang::driver::Emit;
using slang::driver_tests::kOtherArchitecture;
using slang::driver_tests::kOtherProcessor;
using slang::driver_tests::kOtherSystem;
using slang::driver_tests::kThisSystem;

namespace {

/// @brief What one run of the driver gave.
struct Outcome {
  int status = 0;  ///< Exit status.
  std::string out; ///< Standard output.
  std::string err; ///< Standard error.
};

/// @brief Runs the driver on a small program.
/// @param command The command.
/// @param emit What to write.
/// @param target `--target`.
/// @param cpu `--target-cpu`.
/// @param source The program.
/// @param deny_warnings `--deny-warnings`.
/// @return What it gave.
Outcome drive(Command command, Emit emit, const std::string& target, const std::string& cpu = "",
              const std::string& source = "fun main() { println(\"hi\"); }\n",
              bool deny_warnings = false) {
  DriverOptions opts;
  opts.command = command;
  opts.emit = emit;
  opts.target = target;
  opts.target_cpu = cpu;
  opts.std_path = SLANG_SOURCE_STD_DIR;
  opts.deny_warnings = deny_warnings;
  opts.input_files = {"-"};
  slang::driver::Driver driver(opts);
  std::istringstream in(source);
  std::ostringstream out;
  std::ostringstream err;
  Outcome o;
  o.status = driver.run(in, out, err);
  o.out = out.str();
  o.err = err.str();
  return o;
}

} // namespace

TEST_CASE("target: IR for another 64-bit system names it", "[driver][target]") {
  const Outcome o = drive(Command::Build, Emit::Ir, kOtherSystem);
  REQUIRE(o.status == 0);
  CHECK(o.out.contains(std::string("target triple = \"") + kOtherArchitecture +
                       "-unknown-linux-gnu\""));
  // Looking for errors needs neither a runtime nor a linker of that system.
  CHECK(drive(Command::Check, Emit::Exe, kOtherSystem).status == 0);
  // The next build without --target is for this machine again.
  const Outcome host = drive(Command::Build, Emit::Ir, "");
  REQUIRE(host.status == 0);
  CHECK(!host.out.contains(kOtherArchitecture));
}

TEST_CASE("target: sizes and alignments are those of the target", "[driver][target]") {
  const auto layout_for = [](const std::string& target) {
    return drive(Command::Build, Emit::Layout, target, "",
                 "struct Wide { flag: bool; value: i128; }\n"
                 "fun main() { println(f\"{size_of![Wide]()}\"); }\n")
        .out;
  };
  // IBM Z aligns nothing to more than 8 bytes, whatever this machine does.
  CHECK(layout_for("s390x-linux-gnu").contains("struct Wide: size 24, align 8"));
  CHECK(layout_for("x86_64-linux-gnu").contains("struct Wide: size 32, align 16"));
  CHECK(layout_for("aarch64-linux-gnu").contains("struct Wide: size 32, align 16"));
}

TEST_CASE("target: unknown, 32-bit and unusable choices are refused", "[driver][target]") {
  const Outcome typo = drive(Command::Build, Emit::Ir, "arch64-linux");
  CHECK(typo.status == 2);
  CHECK(typo.err.contains("did you mean 'aarch64'"));

  CHECK(drive(Command::Build, Emit::Ir, "armv7-linux-gnueabihf").status == 2);
  CHECK(drive(Command::Run, Emit::Exe, kOtherSystem).status == 2);
  CHECK(drive(Command::Build, Emit::Ir, kOtherSystem, "native").status == 2);
  CHECK(drive(Command::Build, Emit::Ir, kOtherSystem, kOtherProcessor).status == 0);
}

TEST_CASE("target: a program for another system is linked with that system's runtime",
          "[driver][target][link]") {
  namespace fs = std::filesystem;
  const fs::path dir = slang::test_support::unique_temp_dir("slang_cross_link_test");
  std::error_code ec;
  fs::remove_all(dir, ec);
  const fs::path libraries = dir / "lib";
  const fs::path for_other = libraries / kOtherSystem;
  fs::create_directories(for_other);
  std::ofstream(dir / "main.sl") << "fun main() { println(\"hi\"); }\n";
  // Stands in for a compiler that links for the other system: it writes down what it was asked to
  // do, and makes the file that is named after `-o`.
  std::ofstream(dir / "linker") << "#!/bin/sh\nprintf '%s\\n' \"$@\" > '"
                                << (dir / "asked").string()
                                << "'\nwhile [ \"$1\" != -o ]; do shift; done\n: > \"$2\"\n";
  fs::permissions(dir / "linker", fs::perms::owner_all);
  REQUIRE(::setenv("SLANG_LIB_DIR", libraries.c_str(), 1) == 0);

  const std::string target_option = std::string("--target=") + kOtherSystem;
  const auto build = [&] {
    auto opts = slang::driver_tests::parse({"build", target_option.c_str()});
    REQUIRE(opts.has_value());
    opts->input_files = {(dir / "main.sl").string()};
    opts->output_path = (dir / "program").string();
    opts->linker = (dir / "linker").string();
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const int status = slang::driver::Driver(*opts).run(in, out, err);
    return Outcome{.status = status, .out = out.str(), .err = err.str()};
  };

  // Archives of this machine would not do, and the message says where the right ones belong.
  std::ofstream(libraries / "libslang_rt.a") << "";
  std::ofstream(libraries / "libslang_bigint.a") << "";
  const Outcome missing = build();
  CHECK(missing.status == 1);
  CHECK(missing.err.contains("libslang_rt.a"));
  CHECK(missing.err.contains(kOtherSystem));
  CHECK_FALSE(fs::exists(dir / "asked"));

  std::ofstream(for_other / "libslang_rt.a") << "";
  std::ofstream(for_other / "libslang_bigint.a") << "";
  const Outcome linked = build();
  INFO(linked.err);
  CHECK(linked.status == 0);
  std::ifstream file(dir / "asked");
  const std::string asked{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
  CHECK(asked.contains((for_other / "libslang_rt.a").string() + "\n"));
  CHECK(asked.contains((for_other / "libslang_bigint.a").string() + "\n"));
  CHECK_FALSE(asked.contains((libraries / "libslang_rt.a").string() + "\n"));

  ::unsetenv("SLANG_LIB_DIR");
  fs::remove_all(dir, ec);
}

TEST_CASE("target: this machine written out is still this machine", "[driver][target]") {
  CHECK(drive(Command::Build, Emit::Ir, kThisSystem, "native").status == 0);
}

TEST_CASE("target: --linker names a compiler and belongs to build", "[driver][target]") {
  const auto named = slang::driver_tests::parse({"build", "--linker=clang++", "main.sl"});
  REQUIRE(named.has_value());
  CHECK(named->linker == "clang++");
  CHECK_FALSE(slang::driver_tests::parse({"build", "--linker=", "main.sl"}).has_value());
  CHECK_FALSE(slang::driver_tests::parse({"run", "--linker=clang++", "main.sl"}).has_value());
}

TEST_CASE("target: a system that nobody has tried gives a warning", "[driver][target]") {
  const Outcome untried = drive(Command::Build, Emit::Ir, "riscv64-linux-gnu");
  CHECK(untried.status == 0);
  CHECK(untried.err.contains("warning"));
  CHECK(untried.err.contains("riscv64-linux-gnu"));
  CHECK(drive(Command::Build, Emit::Ir, "riscv64-linux-gnu", "", "fun main() {}\n", true).status ==
        1);
  CHECK(drive(Command::Build, Emit::Ir, "aarch64-linux-gnu", "", "fun main() {}\n", true).status ==
        0);
  CHECK(drive(Command::Build, Emit::Ir, "").err.empty());
}

TEST_CASE("target: std.target has the numbers of the target", "[driver][target]") {
  const auto layout_for = [](const std::string& target, const std::string& cpu = "") {
    return drive(Command::Build, Emit::Layout, target, cpu,
                 "import std.target;\n"
                 "struct Vector { bytes: [target.VECTOR_BYTES]u8; }\n"
                 "struct Line { bytes: [target.CACHE_LINE_BYTES]u8; }\n"
                 "struct Pointer { bits: [target.POINTER_BITS]u8; }\n"
                 "fun main() { println(size_of![Vector]() + size_of![Line]() + "
                 "size_of![Pointer]()); }\n")
        .out;
  };
  const std::string plain = layout_for("x86_64-linux-gnu");
  INFO(plain);
  CHECK(plain.contains("struct Vector: size 16,"));
  CHECK(plain.contains("struct Line: size 64,"));
  CHECK(plain.contains("struct Pointer: size 64,"));
  CHECK(layout_for("x86_64-linux-gnu", "x86-64-v3").contains("struct Vector: size 32,"));
  CHECK(layout_for("aarch64-linux-gnu").contains("struct Line: size 128,"));
  // Without vectors in every processor of the kind.
  CHECK(layout_for("s390x-linux-gnu").contains("struct Vector: size 16,"));
}
