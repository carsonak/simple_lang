/// @file
/// @brief The processor that compiled code is made for (`--target-cpu`).

#ifndef SLANG_CODEGEN_TARGET_CPU_HPP
#define SLANG_CODEGEN_TARGET_CPU_HPP

#include <expected>
#include <string>

namespace slang::codegen {

/// @brief The processor that machine code is made for, with its features.
struct TargetCpu {
    std::string name;     ///< LLVM's name, such as `x86-64` or `znver4`.
    std::string features; ///< Feature string, such as `+avx2`; empty for the CPU's own.
};

/// @brief Picks the processor for this process's code (`--target-cpu`).
/// @param name A CPU LLVM knows for the host's architecture, `native` for this
///             machine's own, or empty for the default (`x86-64` on x86-64,
///             `generic` elsewhere).
/// @return Nothing, or why the name is not known, with the nearest known name.
/// @note One choice per process: the driver sets it before it compiles
///       anything, and every TargetMachine and the ThinLTO backend read it.
[[nodiscard]] std::expected<void, std::string> select_target_cpu(const std::string& name);

/// @brief The processor chosen by select_target_cpu(), or the default.
/// @return Its name and features.
[[nodiscard]] TargetCpu target_cpu();

} // namespace slang::codegen

#endif // SLANG_CODEGEN_TARGET_CPU_HPP
