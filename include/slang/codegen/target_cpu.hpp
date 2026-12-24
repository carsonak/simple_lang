/// @file
/// @brief The processor that compiled code is made for (`--target-cpu`).

#ifndef SLANG_CODEGEN_TARGET_CPU_HPP
#define SLANG_CODEGEN_TARGET_CPU_HPP

#include "slang/support/target_features.hpp"

#include <cstdint>
#include <expected>
#include <string>

namespace slang::codegen {

/// @brief The processor that machine code is made for, with its features.
struct TargetCpu {
  std::string name;     ///< LLVM's name, such as `x86-64` or `znver4`.
  std::string features; ///< Feature string, such as `+avx2`; empty for the CPU's own.
};

/// @brief How well the compiler and the runtime are tested for a system.
enum class SupportLevel : std::uint8_t {
  Tested,  ///< All tests run on it.
  Checked, ///< Tests look at the code that is made for it, but programs are not run.
  Untried, ///< LLVM can make code for it, and nobody has looked.
};

/// @brief Picks the system that this process's code is for (`--target`).
/// @param triple An LLVM target triple such as `aarch64-linux-gnu`, or empty
///               for the machine that runs the compiler.
/// @return Nothing, or why LLVM does not know it, with the nearest known architecture.
/// @note Call before select_target_cpu(), whose names depend on it.
[[nodiscard]] std::expected<void, std::string> select_target(const std::string& triple);

/// @brief The triple chosen by select_target(), or the host's.
/// @return The triple.
[[nodiscard]] std::string target_triple();

/// @brief Tells how well the chosen target is tested.
/// @return Its level.
[[nodiscard]] SupportLevel support_level();

/// @brief The width of an address of the chosen target.
/// @return Its bits.
[[nodiscard]] std::uint32_t pointer_bits();

/// @brief Tells how wide a vector register is that every processor of the target has.
/// @return Its bits, or 0 when vectors are an extra there.
[[nodiscard]] unsigned baseline_vector_bits();

/// @brief Tells whether code is made for the machine that runs the compiler.
/// @return False after select_target() named another system.
[[nodiscard]] bool targets_host();

/// @brief Picks the processor for this process's code (`--target-cpu`).
/// @param name A CPU LLVM knows for the target's architecture, `native` for this
///             machine's own, or empty for the default (`x86-64` on x86-64,
///             `generic` elsewhere).
/// @return Nothing, or why the name is not known, with the nearest known name.
/// @note One choice per process: the driver sets it before it compiles anything, and every
///       TargetMachine and the ThinLTO backend read it.
[[nodiscard]] std::expected<void, std::string> select_target_cpu(const std::string& name);

/// @brief The processor chosen by select_target_cpu(), or the default.
/// @return Its name and features.
[[nodiscard]] TargetCpu target_cpu();

/// @brief Describes the chosen `--target` and `--target-cpu` for the rest of the compiler: the name
///        of the architecture, what the processor can do, and the widths that programs may ask for.
/// @return Populated TargetInfo for semantic analysis and codegen.
[[nodiscard]] support::TargetInfo current_target_info();

} // namespace slang::codegen

#endif // SLANG_CODEGEN_TARGET_CPU_HPP
