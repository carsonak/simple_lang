/// @file
/// @brief The compiler, the standard library, and the runtime agree on the runtime's functions.
///
/// The code generator takes the signatures from the C headers, so only what is declared a second
/// time, with `extern "C"`, can be wrong.

#include "chosen_target.hpp"
#include "runtime_functions.hpp"

#include "slang/driver/driver.hpp"

#include <catch2/catch_test_macros.hpp>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/LLVMContext.h>

#include <filesystem>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace slang::codegen {
namespace {

/// @brief Compiles a program to LLVM IR, with the standard library of this source tree.
/// @param text The program.
/// @param errors Receives what the compiler reports.
/// @param target `--target`, or empty for this machine.
/// @return Its exit status.
int compile(const std::string& text, std::string& errors, const std::string& target = "") {
  const ChosenTarget chosen(target);
  driver::DriverOptions options;
  options.command = driver::Command::Build;
  options.emit = driver::Emit::Ir;
  options.std_path = SLANG_SOURCE_STD_DIR;
  options.allow_unused = true;
  options.target = target;
  options.input_files = {"-"};
  std::istringstream in(text);
  std::ostringstream out;
  std::ostringstream err;
  const int status = driver::Driver(options).run(in, out, err);
  errors = err.str();
  return status;
}

} // namespace

TEST_CASE("The table holds each runtime function once, with its address", "[codegen][runtime]") {
  std::set<std::string_view> names;
  for (const RuntimeFunction& function : runtime_functions()) {
    INFO(function.name);
    CHECK(function.name.starts_with("slang_rt_"));
    CHECK(function.address != nullptr);
    CHECK(names.insert(function.name).second);
    CHECK(find_runtime_function(function.name) == &function);
  }
  CHECK(find_runtime_function("slang_rt_no_such_function") == nullptr);
}

TEST_CASE("A wrong declaration of a runtime function is noticed", "[codegen][runtime]") {
  llvm::LLVMContext context;
  llvm::Type* const i32 = llvm::Type::getInt32Ty(context);
  llvm::Type* const i64 = llvm::Type::getInt64Ty(context);
  llvm::Type* const ptr = llvm::PointerType::getUnqual(context);
  llvm::Type* const nothing = llvm::Type::getVoidTy(context);
  const auto differs = [](std::string_view name, llvm::Type* result,
                          const std::vector<llvm::Type*>& params) {
    return !describe_mismatch(name, llvm::FunctionType::get(result, params, false)).empty();
  };

  // void* slang_rt_region_alloc(SlangRegion* region, uint64_t size, uint64_t align)
  constexpr std::string_view kAlloc = "slang_rt_region_alloc";
  CHECK_FALSE(differs(kAlloc, ptr, {ptr, i64, i64}));
  CHECK(differs(kAlloc, ptr, {ptr, i64}));           // too few
  CHECK(differs(kAlloc, ptr, {ptr, i64, i64, i64})); // too many
  CHECK(differs(kAlloc, ptr, {ptr, i64, i32}));      // too small
  CHECK(differs(kAlloc, i64, {ptr, i64, i64}));      // another result
  CHECK(differs(kAlloc, nothing, {ptr, i64, i64}));  // no result

  // void slang_rt_arg_at(int64_t index, SlangStr* out)
  constexpr std::string_view kArgument = "slang_rt_arg_at";
  CHECK_FALSE(differs(kArgument, nothing, {i64, ptr}));
  CHECK(differs(kArgument, llvm::StructType::get(context, {ptr, i64}), {i64})); // in registers
  CHECK(differs(kArgument, nothing, {ptr, i64}));                               // another order

  CHECK(differs("slang_rt_no_such_function", nothing, {}));
  CHECK_FALSE(differs("puts", i32, {ptr})); // not of the runtime
}

TEST_CASE("The standard library declares runtime functions as they are", "[codegen][runtime]") {
  // Each module is imported, so all that it declares is looked at, whether it is used or not.
  std::string program;
  int count = 0;
  for (const auto& module : std::filesystem::directory_iterator(SLANG_SOURCE_STD_DIR)) {
    if (!module.is_directory())
      continue;
    program += "import std." + module.path().filename().string() + ";\n";
    ++count;
  }
  CHECK(count > 5);
  program += "fun main() {}\n";
  std::string errors;
  // Code for certain processors must not get in the way of the others.
  for (const char* target : {"x86_64-linux-gnu", "aarch64-linux-gnu"}) {
    const int status = compile(program, errors, target);
    INFO(target << '\n' << errors);
    CHECK(status == 0);
  }

  // The same look finds a wrong declaration that nothing uses. Take a function that `std` does not
  // declare: only the first declaration of a C function counts, wherever it is.
  const std::string name = "slang_rt_region_reset";
  const std::string right = "extern \"C\" fun " + name + "(r: RawPtr);\n";
  const std::string wrong = "extern \"C\" fun " + name + "(r: RawPtr) -> u32;\n";
  CHECK(compile(right + "fun main() {}\n", errors) == 0);
  CHECK(compile(wrong + "fun main() {}\n", errors) != 0);
  CHECK(errors.contains(name));
}

} // namespace slang::codegen
