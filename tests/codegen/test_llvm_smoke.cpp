#include <catch2/catch_test_macros.hpp>

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>

#include <sstream>
#include <string>

#include "slang/codegen/llvm_context.hpp"
#include "slang/support/logger.hpp"

using namespace slang::codegen;
using namespace slang::support;

namespace {

void emit_binary_add(llvm::Module& mod, llvm::LLVMContext& ctx,
                     const char* name, unsigned bit_width)
{
    auto* int_ty = llvm::IntegerType::get(ctx, bit_width);
    auto* fn_ty = llvm::FunctionType::get(int_ty, {int_ty, int_ty}, false);
    auto* fn = llvm::Function::Create(fn_ty, llvm::Function::ExternalLinkage,
                                      name, mod);
    auto* entry = llvm::BasicBlock::Create(ctx, "entry", fn);
    llvm::IRBuilder<> builder(entry);
    auto* lhs = fn->getArg(0);
    auto* rhs = fn->getArg(1);
    auto* sum = builder.CreateAdd(lhs, rhs, "sum");
    builder.CreateRet(sum);
}

} // namespace

TEST_CASE("LlvmBackendContext builds and verifies i64 and arbitrary i24 IR",
          "[codegen][llvm]")
{
    std::ostringstream log_sink;
    Logger logger(LoggerConfig{.level = LogLevel::Debug,
                               .categories = LogCategory::Codegen},
                  &log_sink);

    LlvmBackendContext backend(&logger);
    auto mod = backend.create_module("slang_smoke");
    REQUIRE(mod != nullptr);

    emit_binary_add(*mod, backend.context(), "add_i64", 64);
    emit_binary_add(*mod, backend.context(), "add_i24", 24);

    auto verified = backend.verify_module(*mod);
    REQUIRE(verified.has_value());

    const std::string ir = backend.emit_ir_string(*mod);
    CHECK(ir.find("define i64 @add_i64(i64") != std::string::npos);
    CHECK(ir.find("add i64") != std::string::npos);
    CHECK(ir.find("define i24 @add_i24(i24") != std::string::npos);
    CHECK(ir.find("add i24") != std::string::npos);

    CHECK(log_sink.str().find("[debug][codegen] begin verify_module") !=
          std::string::npos);
}

TEST_CASE("LlvmBackendContext reports invalid IR cleanly without exceptions",
          "[codegen][llvm]")
{
    LlvmBackendContext backend;
    auto mod = backend.create_module("slang_broken");
    auto* void_ty = llvm::Type::getVoidTy(backend.context());
    auto* fn_ty = llvm::FunctionType::get(void_ty, false);
    auto* fn = llvm::Function::Create(fn_ty, llvm::Function::ExternalLinkage,
                                      "missing_ret", *mod);
    // Block with no terminator fails LLVM verification.
    llvm::BasicBlock::Create(backend.context(), "entry", fn);

    auto res = backend.verify_module(*mod);
    REQUIRE_FALSE(res.has_value());
    CHECK_FALSE(res.error().empty());
}
