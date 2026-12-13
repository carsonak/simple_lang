#ifndef SLANG_CODEGEN_LLVM_CONTEXT_HPP
#define SLANG_CODEGEN_LLVM_CONTEXT_HPP

#include <expected>
#include <memory>
#include <string>
#include <string_view>

#include "slang/support/logger.hpp"

namespace llvm {
class LLVMContext;
class Module;
} // namespace llvm

namespace slang::codegen {

/// Manages native target initialization, an LLVM 21 LLVMContext, module
/// creation, and verification without C++ exceptions.
class LlvmBackendContext {
public:
    explicit LlvmBackendContext(support::Logger* logger = nullptr);
    ~LlvmBackendContext();

    LlvmBackendContext(const LlvmBackendContext&) = delete;
    LlvmBackendContext& operator=(const LlvmBackendContext&) = delete;

    [[nodiscard]] llvm::LLVMContext& context() noexcept;
    [[nodiscard]] std::unique_ptr<llvm::Module>
    create_module(std::string_view name);

    [[nodiscard]] std::expected<void, std::string>
    verify_module(const llvm::Module& module) const;

    [[nodiscard]] std::string emit_ir_string(const llvm::Module& module) const;

private:
    support::Logger* logger_;
    std::unique_ptr<llvm::LLVMContext> context_;
};

} // namespace slang::codegen

#endif // SLANG_CODEGEN_LLVM_CONTEXT_HPP
