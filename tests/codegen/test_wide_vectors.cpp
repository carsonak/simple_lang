/// @file
/// @brief Values with wide vectors go through memory, whatever calls what.

#include "c_signatures.hpp"
#include "wide_vectors.hpp"

#include <catch2/catch_test_macros.hpp>
#include <llvm/AsmParser/Parser.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/raw_ostream.h>

#include <memory>
#include <string>

namespace slang::codegen {
namespace {

constexpr unsigned kBaseline = 128;

/// @brief Reads a module from its text.
/// @param context Owns the types.
/// @param text LLVM IR.
/// @return The module.
std::unique_ptr<llvm::Module> parse(llvm::LLVMContext& context, const char* text) {
  llvm::SMDiagnostic error;
  std::unique_ptr<llvm::Module> module = llvm::parseAssemblyString(text, error, context);
  INFO(error.getMessage().str());
  REQUIRE(module != nullptr);
  return module;
}

/// @brief Shows a module.
/// @param module The module.
/// @return LLVM IR.
std::string text_of(const llvm::Module& module) {
  std::string text;
  llvm::raw_string_ostream out(text);
  module.print(out, nullptr);
  return text;
}

/// @brief Shows the signature of a function.
/// @param module Its module.
/// @param name Its name.
/// @return The LLVM type, such as `void (ptr, ptr)`.
std::string signature(const llvm::Module& module, const char* name) {
  const llvm::Function* function = module.getFunction(name);
  REQUIRE(function != nullptr);
  std::string text;
  llvm::raw_string_ostream out(text);
  function->getFunctionType()->print(out);
  return text;
}

/// @brief Runs the step, and checks that the module is valid and has nothing left to change.
/// @param module The module.
/// @param baseline Width of the vector registers that every processor has.
void change(llvm::Module& module, unsigned baseline = kBaseline) {
  pass_wide_vectors_in_memory(module, baseline);
  std::string problems;
  llvm::raw_string_ostream out(problems);
  const bool is_broken = llvm::verifyModule(module, &out);
  INFO(problems);
  CHECK_FALSE(is_broken);
  CHECK(find_wide_vector_in_signature(module, baseline) == std::nullopt);
  const std::string once = text_of(module);
  pass_wide_vectors_in_memory(module, baseline);
  CHECK(text_of(module) == once);
}

} // namespace

TEST_CASE("Only vectors wider than every processor's registers are wide", "[codegen][vectors]") {
  llvm::LLVMContext context;
  auto* i64 = llvm::Type::getInt64Ty(context);
  auto* i1 = llvm::Type::getInt1Ty(context);
  auto* pair = llvm::FixedVectorType::get(i64, 2);
  auto* four = llvm::FixedVectorType::get(i64, 4);
  CHECK_FALSE(holds_wide_vector(*i64, kBaseline));
  CHECK_FALSE(holds_wide_vector(*llvm::Type::getVoidTy(context), kBaseline));
  CHECK_FALSE(holds_wide_vector(*pair, kBaseline));
  CHECK(holds_wide_vector(*four, kBaseline));
  // A system where vectors are an extra
  CHECK(holds_wide_vector(*pair, 0));
  CHECK_FALSE(holds_wide_vector(*i64, 0));
  // Inside of other values
  CHECK(holds_wide_vector(*llvm::StructType::get(i64, four), kBaseline));
  CHECK(holds_wide_vector(*llvm::ArrayType::get(llvm::StructType::get(four), 2), kBaseline));
  CHECK_FALSE(holds_wide_vector(*llvm::StructType::get(i64, pair), kBaseline));
  // A lane of a mask takes a byte
  CHECK_FALSE(holds_wide_vector(*llvm::FixedVectorType::get(i1, 16), kBaseline));
  CHECK(holds_wide_vector(*llvm::FixedVectorType::get(i1, 32), kBaseline));
}

TEST_CASE("Functions and calls change together", "[codegen][vectors]") {
  llvm::LLVMContext context;
  const auto module = parse(context, R"(
    %Pair = type { i64, <4 x i64> }
    @table = constant [2 x ptr] [ptr @twice, ptr @in_pair]
    define <4 x i64> @twice(<4 x i64> %v) {
      %r = add <4 x i64> %v, %v
      ret <4 x i64> %r
    }
    define %Pair @in_pair(i8 zeroext %n, %Pair %p, i8 signext %m) {
    entry:
      %is_zero = icmp eq i8 %n, 0
      br i1 %is_zero, label %one, label %other
    one:
      ret %Pair %p
    other:
      ret %Pair zeroinitializer
    }
    declare <4 x i64> @elsewhere(i64, <4 x i64>)
    define <4 x i64> @calls(ptr %f, <4 x i64> %v) {
      %a = call <4 x i64> @twice(<4 x i64> %v)
      %b = call <4 x i64> %f(<4 x i64> %a)
      %c = call <4 x i64> @elsewhere(i64 1, <4 x i64> %b)
      %p = insertvalue %Pair zeroinitializer, <4 x i64> %c, 1
      %q = call %Pair @in_pair(i8 zeroext 1, %Pair %p, i8 signext 2)
      %d = extractvalue %Pair %q, 1
      ret <4 x i64> %d
    })");
  CHECK(find_wide_vector_in_signature(*module, kBaseline) == "twice");
  change(*module);
  CHECK(signature(*module, "twice") == "void (ptr, ptr)");
  CHECK(signature(*module, "in_pair") == "void (i8, ptr, i8, ptr)");
  CHECK(signature(*module, "elsewhere") == "void (i64, ptr, ptr)");
  CHECK(signature(*module, "calls") == "void (ptr, ptr, ptr)");

  // What was known about the other parameters still belongs to them
  const llvm::Function& in_pair = *module->getFunction("in_pair");
  CHECK(in_pair.hasParamAttribute(0, llvm::Attribute::ZExt));
  CHECK(in_pair.hasParamAttribute(2, llvm::Attribute::SExt));
  CHECK(in_pair.getParamDereferenceableBytes(1) == 64);
  CHECK(text_of(*module).contains("@table = constant [2 x ptr] [ptr @twice, ptr @in_pair]"));
}

TEST_CASE("Narrow vectors, C functions and LLVM's own stay as they are", "[codegen][vectors]") {
  llvm::LLVMContext context;
  const auto module = parse(context, R"(
    declare <4 x i64> @from_c(<4 x i64>)
    declare i64 @llvm.vector.reduce.add.v4i64(<4 x i64>)
    define <2 x i64> @narrow(<2 x i64> %v) { ret <2 x i64> %v }
    define i64 @calls(ptr %place) {
      %v = load <4 x i64>, ptr %place
      %a = call <4 x i64> @from_c(<4 x i64> %v)
      %b = call i64 @llvm.vector.reduce.add.v4i64(<4 x i64> %a)
      ret i64 %b
    })");
  mark_as_c_function(*module->getFunction("from_c"));
  const std::string before = text_of(*module);
  change(*module);
  CHECK(text_of(*module) == before);
}

} // namespace slang::codegen
