/// @file
/// @brief `--target`: which system compiled code is made for.

#include "slang/driver/driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>

using slang::driver::Command;
using slang::driver::DriverOptions;
using slang::driver::Emit;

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
  const Outcome o = drive(Command::Build, Emit::Ir, "aarch64-linux-gnu");
  REQUIRE(o.status == 0);
  CHECK(o.out.find("target triple = \"aarch64-unknown-linux-gnu\"") != std::string::npos);
  // The next build without --target is for this machine again.
  const Outcome host = drive(Command::Build, Emit::Ir, "");
  REQUIRE(host.status == 0);
  CHECK(host.out.find("aarch64") == std::string::npos);
}

TEST_CASE("target: sizes and alignments are those of the target", "[driver][target]") {
  const auto layout_for = [](const std::string& target) {
    return drive(Command::Build, Emit::Layout, target, "",
                 "struct Wide { flag: bool; value: i128; }\n"
                 "fun main() { println(f\"{size_of![Wide]()}\"); }\n")
        .out;
  };
  // IBM Z aligns nothing to more than 8 bytes, whatever this machine does.
  CHECK(layout_for("s390x-linux-gnu").find("struct Wide: size 24, align 8") != std::string::npos);
  CHECK(layout_for("x86_64-linux-gnu").find("struct Wide: size 32, align 16") != std::string::npos);
  CHECK(layout_for("aarch64-linux-gnu").find("struct Wide: size 32, align 16") !=
        std::string::npos);
}

TEST_CASE("target: unknown, 32-bit and unusable choices are refused", "[driver][target]") {
  const Outcome typo = drive(Command::Build, Emit::Ir, "arch64-linux");
  CHECK(typo.status == 2);
  CHECK(typo.err.find("did you mean 'aarch64'") != std::string::npos);

  CHECK(drive(Command::Build, Emit::Ir, "armv7-linux-gnueabihf").status == 2);
  CHECK(drive(Command::Run, Emit::Exe, "aarch64-linux-gnu").status == 2);
  CHECK(drive(Command::Build, Emit::Exe, "aarch64-linux-gnu").status == 2);
  CHECK(drive(Command::Build, Emit::Ir, "aarch64-linux-gnu", "native").status == 2);
  CHECK(drive(Command::Build, Emit::Ir, "aarch64-linux-gnu", "cortex-a76").status == 0);
}

TEST_CASE("target: a system that nobody has tried gives a warning", "[driver][target]") {
  const Outcome untried = drive(Command::Build, Emit::Ir, "riscv64-linux-gnu");
  CHECK(untried.status == 0);
  CHECK(untried.err.find("warning") != std::string::npos);
  CHECK(untried.err.find("riscv64-linux-gnu") != std::string::npos);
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
  CHECK(plain.find("struct Vector: size 16,") != std::string::npos);
  CHECK(plain.find("struct Line: size 64,") != std::string::npos);
  CHECK(plain.find("struct Pointer: size 64,") != std::string::npos);
  CHECK(layout_for("x86_64-linux-gnu", "x86-64-v3").find("struct Vector: size 32,") !=
        std::string::npos);
  CHECK(layout_for("aarch64-linux-gnu").find("struct Line: size 128,") != std::string::npos);
  // Without vectors in every processor of the kind.
  CHECK(layout_for("s390x-linux-gnu").find("struct Vector: size 16,") != std::string::npos);
}
