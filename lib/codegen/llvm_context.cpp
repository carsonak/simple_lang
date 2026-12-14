/// @file
/// @brief Implementation of slang::codegen::LlvmBackendContext.

#include "slang/codegen/llvm_context.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>

#include <format>
#include <mutex>

namespace slang::codegen {

namespace {

/// @brief Initializes LLVM's native target, asm printer, and asm parser exactly once.
void initialize_native_llvm_target_once()
{
    // LLVM target registration mutates global registries; guard with call_once
    // so multiple contexts or tests can initialize safely.
    static std::once_flag init_flag;
    std::call_once(init_flag, []() {
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::InitializeNativeTargetAsmParser();
    });
}

} // namespace

LlvmBackendContext::LlvmBackendContext(support::Logger* logger)
    : logger_(logger), context_(std::make_unique<llvm::LLVMContext>())
{
    initialize_native_llvm_target_once();
    if (logger_ != nullptr)
        logger_->debug(support::LogCategory::Codegen,
                       "initialized LLVM backend context");
}

LlvmBackendContext::~LlvmBackendContext() = default;

llvm::LLVMContext& LlvmBackendContext::context() noexcept
{
    return *context_;
}

std::unique_ptr<llvm::LLVMContext> LlvmBackendContext::take_context()
{
    auto out = std::move(context_);
    context_ = std::make_unique<llvm::LLVMContext>();
    return out;
}

std::unique_ptr<llvm::Module>
LlvmBackendContext::create_module(std::string_view name)
{
    if (logger_ != nullptr) {
        logger_->log_lazy(support::LogLevel::Debug,
                          support::LogCategory::Codegen, [&name]() {
                              return std::format("creating LLVM module '{}'",
                                                 name);
                          });
    }
    return std::make_unique<llvm::Module>(llvm::StringRef(name.data(), name.size()),
                                          *context_);
}

std::expected<void, std::string>
LlvmBackendContext::verify_module(const llvm::Module& module) const
{
    support::ScopedPhaseTimer timer(logger_, support::LogCategory::Codegen,
                                    "verify_module");
    std::string err_buf;
    llvm::raw_string_ostream err_stream(err_buf);
    if (llvm::verifyModule(module, &err_stream)) {
        err_stream.flush();
        if (logger_ != nullptr) {
            logger_->error(support::LogCategory::Codegen,
                           std::format("LLVM verification failed: {}", err_buf));
        }
        return std::unexpected(std::move(err_buf));
    }
    return {};
}

std::string
LlvmBackendContext::emit_ir_string(const llvm::Module& module) const
{
    std::string ir;
    llvm::raw_string_ostream os(ir);
    module.print(os, nullptr);
    os.flush();
    return ir;
}

} // namespace slang::codegen
