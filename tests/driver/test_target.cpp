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
/// @return What it gave.
Outcome drive(Command command, Emit emit, const std::string& target, const std::string& cpu = "",
              const std::string& source = "fun main() { println(\"hi\"); }\n") {
  DriverOptions opts;
  opts.command = command;
  opts.emit = emit;
  opts.target = target;
  opts.target_cpu = cpu;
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
