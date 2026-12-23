/// @file
/// @brief The signatures of C functions follow the rules of each system.
///
/// What is expected here is what Clang makes of the same C declarations. test_c_calls.cpp makes
/// such calls, on the system that the tests run on.

#include "c_signatures.hpp"

#include <catch2/catch_test_macros.hpp>
#include <llvm/ADT/SmallVector.h>
#include <llvm/AsmParser/Parser.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/TargetParser/Triple.h>

#include <expected>
#include <memory>
#include <string>

namespace slang::codegen {
namespace {

constexpr const char* kLinuxOnX86 = "x86_64-unknown-linux-gnu";
constexpr const char* kLinuxOnArm = "aarch64-unknown-linux-gnu";
constexpr const char* kAppleOnArm = "arm64-apple-macosx";

/// @brief Declares the C function `f`, calls it, and applies the rules of a system.
class Changed {
public:
  /// @brief Makes the module and changes it.
  /// @param triple The system.
  /// @param result LLVM type of the result.
  /// @param params LLVM types of the parameters.
  Changed(const char* triple, const std::string& result, const std::string& params) {
    // Both kinds of system place these types alike
    const std::string text = "target datalayout = \"e-i64:64-i128:128-n32:64-S128\"\n"
                             "declare " +
                             result + " @f(" + params + ")\n" + "define void @caller(ptr %f) {\n" +
                             "  ret void\n}\n";
    llvm::SMDiagnostic error;
    module_ = llvm::parseAssemblyString(text, error, context_);
    INFO(error.getMessage().str());
    REQUIRE(module_ != nullptr);
    add_call();
    mark_as_c_function(*module_->getFunction("f"));
    outcome_ = pass_structs_as_c(*module_, llvm::Triple(triple));
    std::string problems;
    llvm::raw_string_ostream out(problems);
    const bool is_broken = llvm::verifyModule(*module_, &out);
    INFO(problems);
    CHECK_FALSE(is_broken);
  }

  /// @brief Shows the signature of `f`.
  /// @return Its LLVM type.
  [[nodiscard]] std::string signature() const {
    std::string text;
    llvm::raw_string_ostream out(text);
    module_->getFunction("f")->getFunctionType()->print(out);
    return text;
  }

  /// @brief Shows what is said about one parameter of `f`, which its only call says too.
  /// @param index Its place.
  /// @return The attributes.
  [[nodiscard]] std::string attributes(unsigned index) const {
    const llvm::Function& function = *module_->getFunction("f");
    const auto* call = llvm::cast<llvm::CallInst>(*function.user_begin());
    std::string text = function.getAttributes().getParamAttrs(index).getAsString();
    CHECK(call->getAttributes().getParamAttrs(index).getAsString() == text);
    CHECK(call->getFunctionType() == function.getFunctionType());
    return text;
  }

  /// @brief Returns what the change came to.
  /// @return Nothing, or a message.
  [[nodiscard]] const std::expected<void, std::string>& outcome() const {
    return outcome_;
  }

private:
  /// @brief Lets `caller` call `f` with zeros.
  void add_call() {
    llvm::Function* function = module_->getFunction("f");
    llvm::SmallVector<llvm::Value*, 8> args;
    for (llvm::Type* param : function->getFunctionType()->params())
      args.push_back(llvm::Constant::getNullValue(param));
    llvm::Instruction* end = module_->getFunction("caller")->getEntryBlock().getTerminator();
    llvm::CallInst::Create(function, args, "", end->getIterator());
  }

  llvm::LLVMContext context_;
  std::unique_ptr<llvm::Module> module_;
  std::expected<void, std::string> outcome_;
};

} // namespace

TEST_CASE("On x86-64, every 8 bytes of a small struct take a register", "[codegen][c-abi]") {
  CHECK(Changed(kLinuxOnX86, "{ float, float }", "{ float, float }").signature() ==
        "double (double)");
  CHECK(Changed(kLinuxOnX86, "{ i32, float, double }", "{ i32, float, double }").signature() ==
        "{ i64, double } (i64, double)");
  CHECK(Changed(kLinuxOnX86, "void", "{ double, [3 x i8] }, i32").signature() ==
        "void (double, i64, i32)");
}

TEST_CASE("On x86-64, other structs are copied onto the stack", "[codegen][c-abi]") {
  SECTION("those over 16 bytes") {
    const Changed changed(kLinuxOnX86, "{ i64, i64, i64 }", "i32, { i64, i64, i64 }");
    CHECK(changed.signature() == "void (ptr, i32, ptr)");
    CHECK(changed.attributes(0).contains("sret("));
    CHECK(changed.attributes(2).contains("byval("));
  }
  SECTION("those with a field at an odd address") {
    const Changed changed(kLinuxOnX86, "void", "<{ i8, i32 }>");
    CHECK(changed.attributes(0).contains("byval("));
  }
  SECTION("those that need more registers than are left") {
    const Changed changed(kLinuxOnX86, "void", "i64, i64, i64, i64, i64, { i64, i64 }, { i64 }");
    CHECK(changed.signature() == "void (i64, i64, i64, i64, i64, ptr, i64)");
    CHECK(changed.attributes(5).contains("byval("));
  }
  SECTION("the address of a result takes a register") {
    CHECK(Changed(kLinuxOnX86, "[3 x i64]", "i64, i64, i64, i64, { i64, i64 }").signature() ==
          "void (ptr, i64, i64, i64, i64, ptr)");
    CHECK(Changed(kLinuxOnX86, "[2 x i64]", "i64, i64, i64, i64, { i64, i64 }").signature() ==
          "{ i64, i64 } (i64, i64, i64, i64, i64, i64)");
  }
}

TEST_CASE("On 64-bit ARM, up to four equal floats take a register each", "[codegen][c-abi]") {
  const char* const floats = "{ float, [2 x float] }";
  const Changed on_linux(kLinuxOnArm, floats, floats);
  CHECK(on_linux.signature() == "[3 x float] ([3 x float])");
  CHECK(on_linux.attributes(0) == "alignstack(8)");

  const Changed on_apple(kAppleOnArm, floats, floats);
  CHECK(on_apple.signature() == "[3 x float] ([3 x float])");
  CHECK(on_apple.attributes(0).empty());

  CHECK(Changed(kLinuxOnArm, "void", "[5 x float], { float, double }").signature() ==
        "void (ptr, [2 x i64])");
}

TEST_CASE("On 64-bit ARM, other structs take one or two registers or an address",
          "[codegen][c-abi]") {
  CHECK(Changed(kLinuxOnArm, "{ i8, i8 }", "{ i32, float }, { ptr, i8 }, { i128 }").signature() ==
        "i64 (i64, [2 x i64], i128)");
  const Changed changed(kLinuxOnArm, "{ i64, i64, i8 }", "{ i64, i64, i8 }");
  CHECK(changed.signature() == "void (ptr, ptr)");
  CHECK(changed.attributes(0).contains("sret("));
  CHECK_FALSE(changed.attributes(1).contains("byval("));
}

TEST_CASE("Numbers and pointers go to C as they are", "[codegen][c-abi]") {
  for (const char* triple : {kLinuxOnX86, kLinuxOnArm, "riscv64-unknown-linux-gnu"}) {
    const Changed changed(triple, "double", "i64, ptr, float, i128");
    CHECK(changed.outcome().has_value());
    CHECK(changed.signature() == "double (i64, ptr, float, i128)");
  }
}

TEST_CASE("A struct on a system with unknown rules is refused", "[codegen][c-abi]") {
  for (const char* triple : {"riscv64-unknown-linux-gnu", "x86_64-pc-windows-msvc"}) {
    const Changed changed(triple, "void", "{ i32, i32 }");
    REQUIRE_FALSE(changed.outcome().has_value());
    CHECK(changed.outcome().error().contains("'f'"));
  }
}

} // namespace slang::codegen
