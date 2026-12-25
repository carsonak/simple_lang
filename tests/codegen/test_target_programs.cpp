/// @file
/// @brief The compiler makes valid code for each architecture that is planned for. It is not run.
///
/// The programs of the language tests go through LLVM's verifier and into an object file. On 32-bit
/// systems this finds what still takes a pointer for an `i64`.

#include "chosen_target.hpp"
#include "core_module.hpp"

#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/object_emitter.hpp"
#include "slang/codegen/pass_pipeline.hpp"
#include "slang/codegen/target_cpu.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/parser/parser.hpp"
#include "slang/source/source_buffer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <llvm/IR/Function.h>
#include <llvm/IR/Module.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>
#include <vector>

namespace slang::codegen {
namespace {

/// @brief Lists the programs of `tests/lang` that need no other module than `std.core`.
/// @return Their paths.
std::vector<std::filesystem::path> programs_without_imports() {
  std::vector<std::filesystem::path> found;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(SLANG_LANGUAGE_TESTS)) {
    if (!entry.path().string().ends_with(".run.sl"))
      continue;
    std::ifstream file(entry.path());
    const std::string text(std::istreambuf_iterator<char>(file), {});
    // Some are about features of x86-64.
    const bool for_x86 = text.contains("--target-cpu") || text.contains("target_feature(");
    if (!text.contains("import ") && !for_x86)
      found.push_back(entry.path());
  }
  std::ranges::sort(found);
  return found;
}

/// @brief Compiles a program for the chosen target, to machine code.
/// @param path The program.
/// @return Why that failed, or nothing.
std::string compile(const std::filesystem::path& path) {
  std::ifstream file(path);
  const source::SourceBuffer buffer(path.string(),
                                    std::string(std::istreambuf_iterator<char>(file), {}));
  diag::DiagnosticEngine diag;
  const auto parsed = parser::Parser(buffer, diag).parse_program();
  const hir::HirModule program =
      analyze_with_core("program", parsed.program, diag, current_target_info());
  if (diag.has_errors())
    return std::ranges::find(diag.diagnostics(), diag::DiagnosticSeverity::Error,
                             &diag::Diagnostic::severity)
        ->message;
  LlvmBackendContext backend;
  auto module = emit_llvm_ir(backend, program); // LLVM's verifier looks at it
  if (!module)
    return module.error();
  // Without this, traces break on systems that keep the return address in a register.
  for (const llvm::Function& function : **module) {
    if (!function.isDeclaration() && !function.hasUWTable())
      return "no unwind table for " + function.getName().str();
  }
  if (const auto done = run_optimization_pipeline(**module, OptLevel::O0); !done)
    return done.error();
  const std::filesystem::path object =
      std::filesystem::temp_directory_path() / ("slang_target_" + std::to_string(::getpid()));
  const auto written = emit_object_file(**module, object);
  std::error_code ignored;
  std::filesystem::remove(object, ignored);
  return written ? std::string() : written.error();
}

/// @brief Whether it is known how the C functions of a system take and give structs by value. If it
///        is not, a program with such a function has to be rejected.
enum class StructsInC : std::uint8_t {
  Known,
  Unknown
};

/// @brief Compiles the programs for the chosen target.
/// @param structs What is known about its C functions.
void check_programs(StructsInC structs) {
  const std::vector<std::filesystem::path> programs = programs_without_imports();
  CHECK(programs.size() > 100);
  CHECK(std::ranges::contains(programs, "c_structs.run.sl", &std::filesystem::path::filename));
  for (const std::filesystem::path& program : programs) {
    INFO(program.string());
    if (structs == StructsInC::Unknown && program.filename() == "c_structs.run.sl")
      CHECK(compile(program) != "");
    else
      CHECK(compile(program) == "");
  }
}

} // namespace

// One case for each, so that they can run at the same time.
#define SLANG_CHECK_PROGRAMS_FOR(name, triple, structs)                                            \
  TEST_CASE("Valid code for " name, "[codegen][target]") {                                         \
    const ChosenTarget chosen(triple);                                                             \
    check_programs(structs);                                                                       \
  }

SLANG_CHECK_PROGRAMS_FOR("aarch64", "aarch64-linux-gnu", StructsInC::Known)
SLANG_CHECK_PROGRAMS_FOR("i686", "i686-linux-gnu", StructsInC::Unknown)
SLANG_CHECK_PROGRAMS_FOR("armv7", "armv7-linux-gnueabihf", StructsInC::Unknown)
SLANG_CHECK_PROGRAMS_FOR("riscv64", "riscv64-linux-gnu", StructsInC::Unknown)
SLANG_CHECK_PROGRAMS_FOR("s390x", "s390x-linux-gnu", StructsInC::Unknown)

#undef SLANG_CHECK_PROGRAMS_FOR

} // namespace slang::codegen
