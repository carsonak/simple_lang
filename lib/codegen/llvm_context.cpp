/// @file
/// @brief Implementation of slang::codegen::LlvmBackendContext.

#include "slang/codegen/llvm_context.hpp"

#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"

#include "target_machine.hpp"

#include <llvm/ExecutionEngine/Orc/JITTargetMachineBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>

#include <mutex>
#include <optional>
#include <utility>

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

/// @brief Returns the data layout of the host, computed once.
/// @return Host layout, or nothing when LLVM does not support the host.
const std::optional<llvm::DataLayout>& host_data_layout()
{
    static const std::optional<llvm::DataLayout> layout =
        []() -> std::optional<llvm::DataLayout> {
        auto builder = llvm::orc::JITTargetMachineBuilder::detectHost();
        if (!builder) {
            llvm::consumeError(builder.takeError());
            return std::nullopt;
        }
        auto dl = builder->getDefaultDataLayoutForTarget();
        if (!dl) {
            llvm::consumeError(dl.takeError());
            return std::nullopt;
        }
        return std::move(*dl);
    }();
    return layout;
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
                              return support::format("creating LLVM module '{}'",
                                                 name);
                          });
    }
    auto module = std::make_unique<llvm::Module>(
        llvm::StringRef(name.data(), name.size()), *context_);
    // Lowering asks for type sizes and alignments, so the layout has to be the
    // final one from the start. LLVM's default aligns i64 to 4 bytes.
    if (!targets_host()) {
        // Another system: its own layout, from the machine that makes its code.
        if (auto tm = make_target_machine(OptLevel::O0)) {
            module->setTargetTriple((*tm)->getTargetTriple());
            module->setDataLayout((*tm)->createDataLayout());
        }
    } else if (const auto& layout = host_data_layout()) {
        module->setDataLayout(*layout);
    }
    return module;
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
                           support::format("LLVM verification failed: {}", err_buf));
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
