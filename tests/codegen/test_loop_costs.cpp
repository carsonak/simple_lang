/// @file
/// @brief How much a call counts for in the turn of a loop.

#include "coro_loop_costs.hpp"

#include <catch2/catch_test_macros.hpp>
#include <llvm/AsmParser/Parser.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/SourceMgr.h>

#include <cstdint>
#include <memory>

namespace slang::codegen {
namespace {

/// @brief Bounds one run of a function that only calls another.
/// @param bound What is noted on the other function; 0 for nothing.
/// @param text How the other function, `other`, is declared or defined.
/// @return Instructions.
std::uint64_t cost_of_calling(std::uint32_t bound, const char* text) {
  llvm::LLVMContext context;
  llvm::SMDiagnostic error;
  const std::unique_ptr<llvm::Module> module = llvm::parseAssemblyString(
      std::string("define void @caller() {\n  call void @other()\n  ret void\n}\n") + text, error,
      context);
  INFO(error.getMessage().str());
  REQUIRE(module != nullptr);
  set_work_bound(*module->getFunction("other"), bound);
  InstructionCounts counts;
  return counts.of_block(module->getFunction("caller")->getEntryBlock());
}

} // namespace

TEST_CASE("A function of another unit costs what is noted on it", "[codegen][coroutines]") {
  CHECK(cost_of_calling(0, "declare void @other()") == InstructionCounts::kUnbounded);
  const std::uint64_t cost = cost_of_calling(64, "declare void @other()");
  CHECK(cost >= 64);
  CHECK(cost < 128);
}

TEST_CASE("A function of the same unit is counted itself", "[codegen][coroutines]") {
  CHECK(cost_of_calling(4096, "define void @other() {\n  ret void\n}") < 16);
  CHECK(cost_of_calling(64, "define void @other() {\n  br label %again\n"
                            "again:\n  br label %again\n}") == InstructionCounts::kUnbounded);
}

} // namespace slang::codegen
