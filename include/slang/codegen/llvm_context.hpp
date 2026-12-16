/// @file
/// @brief LLVM 21 backend context lifecycle, module factory, and IR verifier.

#ifndef SLANG_CODEGEN_LLVM_CONTEXT_HPP
#define SLANG_CODEGEN_LLVM_CONTEXT_HPP

#include <expected>
#include <memory>
#include <string>
#include <string_view>

/// @cond
namespace slang::support {
class Logger;
} // namespace slang::support

namespace llvm {
class LLVMContext;
class Module;
} // namespace llvm
/// @endcond

namespace slang {
/// @brief LLVM 21 IR generation and verification backend utilities.
namespace codegen {

/// @brief Owns an `llvm::LLVMContext` and performs thread-safe native target initialization.
class LlvmBackendContext {
public:
    /// @brief Initializes native LLVM targets once and constructs an `LLVMContext`.
    /// @param logger Optional logger for codegen lifecycle and verification events.
    explicit LlvmBackendContext(support::Logger* logger = nullptr);

    /// @brief Destroys the owned `llvm::LLVMContext`.
    ~LlvmBackendContext();

    LlvmBackendContext(const LlvmBackendContext&) = delete;
    LlvmBackendContext& operator=(const LlvmBackendContext&) = delete;

    /// @brief Returns the underlying `llvm::LLVMContext`.
    /// @return Mutable reference to the owned LLVM context.
    [[nodiscard]] llvm::LLVMContext& context() noexcept;

    /// @brief Transfers ownership of the underlying `llvm::LLVMContext` (used by ORC LLJIT).
    /// @return Owning pointer to the LLVM context; this backend allocates a fresh context on demand.
    [[nodiscard]] std::unique_ptr<llvm::LLVMContext> take_context();

    /// @brief Allocates a new `llvm::Module` bound to this context.
    /// @param name Module identifier string.
    /// @return Owning pointer to the created LLVM module, with the data layout
    ///         of the host already set.
    [[nodiscard]] std::unique_ptr<llvm::Module>
    create_module(std::string_view name);

    /// @brief Verifies LLVM IR invariants in @p module without throwing exceptions.
    /// @param module LLVM module to verify.
    /// @return Empty expected on success, or captured LLVM verifier diagnostics on failure.
    [[nodiscard]] std::expected<void, std::string>
    verify_module(const llvm::Module& module) const;

    /// @brief Serializes @p module into human-readable LLVM IR assembly text.
    /// @param module LLVM module to print.
    /// @return IR assembly string.
    [[nodiscard]] std::string emit_ir_string(const llvm::Module& module) const;

private:
    support::Logger* logger_;
    std::unique_ptr<llvm::LLVMContext> context_;
};

} // namespace codegen
} // namespace slang

#endif // SLANG_CODEGEN_LLVM_CONTEXT_HPP
