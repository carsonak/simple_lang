/// @file
/// @brief LLVM 21 ORC `LLJIT` in-process execution engine bound to `slang_rt`.

#ifndef SLANG_CODEGEN_JIT_ENGINE_HPP
#define SLANG_CODEGEN_JIT_ENGINE_HPP

#include <cstdint>
#include <expected>
#include <filesystem>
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

namespace slang::codegen {

/// @brief In-process LLVM 21 ORC `LLJIT` engine with all `slang_rt_*` runtime symbols pre-bound.
class JitEngine {
public:
    /// @brief Creates and initializes a new ORC `LLJIT` instance bound to host `slang_rt` symbols.
    /// @param logger Optional logger for JIT compilation and lookup traces.
    /// @param traces Registers the code as for a debugger, so that a trap
    ///        can name its functions and lines.
    /// @return Owning JitEngine on success, or an LLVM error string.
    [[nodiscard]] static std::expected<std::unique_ptr<JitEngine>, std::string>
    create(support::Logger* logger = nullptr, bool traces = false);

    /// @brief Destroys the underlying ORC `LLJIT` instance.
    ~JitEngine();

    JitEngine(const JitEngine&) = delete;
    JitEngine& operator=(const JitEngine&) = delete;

    /// @brief Transfers @p module and @p context into the JIT for compilation.
    /// @param module Verified LLVM module to compile.
    /// @param context Owning LLVMContext associated with @p module.
    /// @return Empty expected on success, or an LLVM error string.
    [[nodiscard]] std::expected<void, std::string>
    add_module(std::unique_ptr<llvm::Module> module,
               std::unique_ptr<llvm::LLVMContext> context);

    /// @brief Adds machine code that was compiled before, such as a module
    ///        from the build cache.
    /// @param object Path of an object file made for this host.
    /// @return Empty expected on success, or why it could not be read or added.
    [[nodiscard]] std::expected<void, std::string>
    add_object(const std::filesystem::path& object);

    /// @brief Looks up a JIT-compiled symbol address by name.
    /// @param symbol_name Unmangled function symbol name.
    /// @return Raw function address on success, or a lookup error string.
    [[nodiscard]] std::expected<std::uintptr_t, std::string>
    lookup_address(std::string_view symbol_name);

    /// @brief Invokes a nullary JIT-compiled function returning `int64_t`.
    /// @param symbol_name Target function name (e.g. `"main"`).
    /// @return Returned 64-bit integer, or an error string.
    [[nodiscard]] std::expected<std::int64_t, std::string>
    run_i64(std::string_view symbol_name);

    /// @brief Calls a JIT-compiled `fun(out: *mut String)` with an empty `String`.
    /// @param symbol_name Target function name.
    /// @return Copy of the text it wrote, or an error string.
    [[nodiscard]] std::expected<std::string, std::string>
    run_str(std::string_view symbol_name);

private:
    struct Impl;
    explicit JitEngine(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace slang::codegen

#endif // SLANG_CODEGEN_JIT_ENGINE_HPP
