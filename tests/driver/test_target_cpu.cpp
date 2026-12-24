/// @file
/// @brief `--target-cpu`: which processor compiled code is made for.

#include "processors.hpp"
#include "std_program.hpp"

#include "slang/codegen/target_cpu.hpp"
#include "slang/driver/driver.hpp"

#include <catch2/catch_test_macros.hpp>

#include <sstream>
#include <string>

using slang::driver::Command;
using slang::driver::DriverOptions;
using slang::driver::Emit;
using slang::driver_tests::kMisspelledProcessor;
using slang::driver_tests::kWideAddition;
using slang::driver_tests::kWideProcessor;

namespace {

/// @brief A loop over data only known when the program runs, which LLVM vectorizes with the widest
///        registers it may use.
constexpr const char* kSum = R"SL(import std.env;
import std.collections;

fun sum(v: []i64) -> i64 {
    var t: i64 = 0;
    for x <- v { t = t.wrapping_add(x); }
    return t;
}
fun main() {
    var v = collections.Vec![i64]();
    for i <- 0..(10 * env.args_count()) { v.push(i as i64); }
    println(sum(v[..]));
}
)SL";

/// @brief Runs the driver on @p src with @p cpu, building nothing.
/// @param cpu `--target-cpu`.
/// @param[out] err Standard error.
/// @return Exit status.
int check_cpu(const std::string& cpu, std::string& err) {
  DriverOptions opts;
  opts.command = Command::Build;
  opts.emit = Emit::Ir;
  opts.target_cpu = cpu;
  opts.input_files = {"-"};
  slang::driver::Driver driver(opts);
  std::istringstream in(kSum);
  std::ostringstream out;
  std::ostringstream e;
  const int status = driver.run(in, out, e);
  err = e.str();
  return status;
}

/// @brief Builds the program for @p cpu at -O2 and runs a shell test on it.
/// @param name Unique name of the build directory.
/// @param cpu `--target-cpu`, or empty for the default.
/// @param check Shell condition on `program`.
/// @return 0 when the condition holds.
int built_for(const std::string& name, const std::string& cpu, const std::string& check) {
  const int status = run_std_program_with(
      name, kSum,
      [cpu](DriverOptions& o) {
        o.target_cpu = cpu;
        o.opt_level = slang::codegen::OptLevel::O2;
      },
      check);
  (void)slang::codegen::select_target_cpu("");
  return status;
}

} // namespace

TEST_CASE("The target CPU chooses the registers code may use", "[driver][target]") {
  // Prints where it finds them. The runtime must have none either. The sanitizers of a system may
  // be made for newer processors (`amd64v3` packages of Ubuntu), and say nothing about our code.
  const std::string has_wide =
      std::string("objdump -d --no-show-raw-insn program | awk '/>:$/ { name = tolower($2) } "
                  "name !~ /asan|sanitizer|ubsan|lsan|intercept/ && /") +
      kWideAddition + "/ { print name, $0; found = 1 } END { exit !found }'";
  CHECK(built_for("slang_target_base", "", "! " + has_wide) == 0);
  CHECK(built_for("slang_target_wide", kWideProcessor, has_wide) == 0);
}

TEST_CASE("A target CPU that LLVM does not know is rejected", "[driver][target]") {
  std::string err;
  CHECK(check_cpu(kMisspelledProcessor, err) != 0);
  CHECK(err.contains(std::string("unknown CPU '") + kMisspelledProcessor + "'"));
  CHECK(err.contains("did you mean"));
  REQUIRE(slang::codegen::select_target_cpu("").has_value());
}

TEST_CASE("A program built for the native processor runs", "[driver][target]") {
  CHECK(built_for("slang_target_native", "native", "test \"$(./program)\" = 45") == 0);
}
