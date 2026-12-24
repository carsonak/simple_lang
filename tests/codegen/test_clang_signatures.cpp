/// @file
/// @brief C functions are declared as Clang declares them, on every architecture that is planned
///        for.
///
/// The table of runtime functions is worked out while the compiler is built, so nothing else shows
/// whether it is right for other machines. Clang needs no files of those systems for it, since the
/// runtime's headers include only what comes with every C compiler.

#include "c_integers.hpp"
#include "chosen_target.hpp"
#include "runtime_attributes.hpp"
#include "runtime_functions.hpp"

#include "slang/codegen/target_cpu.hpp"
#include "slang/support/target_features.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <llvm/AsmParser/Parser.h>
#include <llvm/IR/Attributes.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/TargetParser/Triple.h>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <unistd.h>

namespace slang::codegen {
namespace {

/// @brief Lets Clang compile C code.
/// @param context Owns the types of the module.
/// @param triple The system that it is for.
/// @param code The code. What it only declares has to be used, or Clang leaves it out.
/// @return What it made.
std::unique_ptr<llvm::Module>
compile_with_clang(llvm::LLVMContext& context, const std::string& triple, const std::string& code) {
  const std::string path =
      (std::filesystem::temp_directory_path() / ("slang_signatures_" + std::to_string(::getpid())))
          .string();
  std::ofstream(path + ".c") << code;
  const std::string command = std::string(SLANG_CLANG) + " --target=" + triple +
                              " -std=c23 -ffreestanding -S -emit-llvm -I " SLANG_INCLUDE_FOLDER
                              " -o " +
                              path + ".ll " + path + ".c";
  INFO(command);
  const int status = std::system(command.c_str());
  llvm::SMDiagnostic error;
  auto module = status == 0 ? llvm::parseAssemblyFile(path + ".ll", error, context) : nullptr;
  std::error_code ignored;
  std::filesystem::remove(path + ".c", ignored);
  std::filesystem::remove(path + ".ll", ignored);
  INFO(error.getMessage().str());
  REQUIRE(module != nullptr);
  return module;
}

/// @brief Shows what matters to callers of a function.
/// @param function Its declaration.
/// @return Types, and how each value is widened or passed, such as `i32 signext (ptr)`.
std::string signature(const llvm::Function& function) {
  using llvm::Attribute;
  const auto show = [](llvm::raw_ostream& out, const llvm::Type& type, llvm::AttributeSet marks) {
    out << type;
    for (const auto kind : {Attribute::SExt, Attribute::ZExt, Attribute::ByVal,
                            Attribute::StructRet, Attribute::InReg}) {
      if (marks.hasAttribute(kind))
        out << ' ' << Attribute::getNameFromAttrKind(kind);
    }
  };
  std::string text;
  llvm::raw_string_ostream out(text);
  const llvm::AttributeList marks = function.getAttributes();
  show(out, *function.getReturnType(), marks.getRetAttrs());
  out << " (";
  for (const llvm::Argument& param : function.args()) {
    if (param.getArgNo() > 0)
      out << ", ";
    show(out, *param.getType(), marks.getParamAttrs(param.getArgNo()));
  }
  out << ')';
  if (function.getCallingConv() != llvm::CallingConv::C)
    out << " convention " << function.getCallingConv();
  return text;
}

const char* any_planned_system() {
  return GENERATE("x86_64-linux-gnu", "aarch64-linux-gnu", "i686-linux-gnu",
                  "armv7-linux-gnueabihf", "riscv64-linux-gnu", "loongarch64-linux-gnu",
                  "powerpc64le-linux-gnu", "s390x-linux-gnu");
}

/// @brief Names the systems whose C types are known, which are more than those planned for.
/// @return One of them for each run of a test.
const char* any_system_with_c() {
  return GENERATE("x86_64-linux-gnu", "aarch64-linux-gnu", "i686-linux-gnu",
                  "armv7-linux-gnueabihf", "riscv64-linux-gnu", "loongarch64-linux-gnu",
                  "powerpc64le-linux-gnu", "s390x-linux-gnu", "x86_64-w64-windows-gnu",
                  "arm64-apple-macos");
}

} // namespace

TEST_CASE("The runtime's functions are declared as in C on every architecture",
          "[codegen][target]") {
  if (std::string_view(SLANG_CLANG).empty())
    SKIP("Clang was not found when the build was configured");
  const std::string triple = any_planned_system();
  INFO(triple);
  std::string code = "#include \"slang/runtime/runtime_abi.h\"\nvoid* const all[] = {\n";
  for (const RuntimeFunction& function : runtime_functions())
    code += "  (void*)" + std::string(function.name) + ",\n";
  code += "};\n";

  llvm::LLVMContext context;
  const auto of_clang = compile_with_clang(context, triple, code);
  const ChosenTarget chosen(triple);
  llvm::Module ours("ours", context);
  for (const RuntimeFunction& function : runtime_functions()) {
    INFO(function.name);
    llvm::Function* const declared =
        llvm::Function::Create(llvm_type_of(context, function), llvm::Function::ExternalLinkage,
                               llvm::StringRef(function.name), ours);
    apply_runtime_attributes(*declared);
    const llvm::Function* const expected = of_clang->getFunction(llvm::StringRef(function.name));
    REQUIRE(expected != nullptr);
    CHECK(signature(*declared) == signature(*expected));
  }
}

TEST_CASE("Small integers are widened as in C on every architecture", "[codegen][target]") {
  if (std::string_view(SLANG_CLANG).empty())
    SKIP("Clang was not found when the build was configured");

  /// A type of C.
  struct Small {
    const char* name; ///< In C.
    unsigned bits;    ///< Its width in LLVM.
    bool is_signed;   ///< Whether it has a sign.
  };

  constexpr std::array kTypes{
      Small{"int8_t", 8, true},     Small{"uint8_t", 8, false}, Small{"int16_t", 16, true},
      Small{"uint16_t", 16, false}, Small{"int32_t", 32, true}, Small{"uint32_t", 32, false},
      Small{"_Bool", 1, false},     Small{"int64_t", 64, true}, Small{"uint64_t", 64, false}};
  const std::string triple = any_planned_system();
  INFO(triple);
  std::string code = "#include <stdint.h>\n";
  std::string uses;
  for (const Small& type : kTypes) {
    const std::string name = "f_" + std::string(type.name);
    code += std::string(type.name) + " " + name + "(" + type.name + ");\n";
    uses += "  (void*)" + name + ",\n";
  }
  code += "void* const all[] = {\n" + uses + "};\n";

  llvm::LLVMContext context;
  const auto of_clang = compile_with_clang(context, triple, code);
  for (const Small& type : kTypes) {
    INFO(type.name);
    const llvm::Function* const function = of_clang->getFunction("f_" + std::string(type.name));
    REQUIRE(function != nullptr);
    REQUIRE(function->getReturnType()->isIntegerTy(type.bits));
    const auto extension =
        c_extension(llvm::Triple(triple), function->getReturnType(), type.is_signed);
    const auto agrees = [&](llvm::AttributeSet marks) {
      return marks.hasAttribute(llvm::Attribute::SExt) == (extension == llvm::Attribute::SExt) &&
             marks.hasAttribute(llvm::Attribute::ZExt) == (extension == llvm::Attribute::ZExt);
    };
    CHECK(agrees(function->getAttributes().getRetAttrs()));
    CHECK(agrees(function->getAttributes().getParamAttrs(0)));
  }
}

TEST_CASE("C's integer types are those of Clang on every system", "[codegen][target]") {
  if (std::string_view(SLANG_CLANG).empty())
    SKIP("Clang was not found when the build was configured");

  /// A type of C and its name in `std.c`.
  struct Named {
    const char* in_c;
    const char* name;
  };

  constexpr std::array kTypes{Named{"char", "__c_char"}, Named{"int", "__c_int"},
                              Named{"unsigned int", "__c_uint"}, Named{"long", "__c_long"},
                              Named{"unsigned long", "__c_ulong"}};
  const std::string triple = any_system_with_c();
  INFO(triple);
  std::string code;
  for (const Named& type : kTypes) {
    code += "int bits_of" + std::string(type.name) + " = 8 * sizeof(" + type.in_c + ");\n";
    code += "int sign_of" + std::string(type.name) + " = (" + type.in_c + ")-1 < 0;\n";
  }

  llvm::LLVMContext context;
  const auto of_clang = compile_with_clang(context, triple, code);
  const auto value = [&of_clang](const std::string& name) {
    const llvm::GlobalVariable* const variable = of_clang->getGlobalVariable(name);
    REQUIRE(variable != nullptr);
    return llvm::cast<llvm::ConstantInt>(variable->getInitializer())->getZExtValue();
  };
  const ChosenTarget chosen(triple);
  const support::TargetInfo target = current_target_info();
  for (const Named& type : kTypes) {
    INFO(type.in_c);
    const auto ours = support::c_integer(target, type.name);
    REQUIRE(ours.has_value());
    CHECK(ours->bits == value("bits_of" + std::string(type.name)));
    CHECK(ours->is_signed == (value("sign_of" + std::string(type.name)) != 0));
  }
}

} // namespace slang::codegen
