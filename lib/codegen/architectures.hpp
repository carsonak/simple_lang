/// @file
/// @brief What the compiler decides itself about each architecture that it makes code for.
///
/// Purpose: supporting another architecture starts with a line in this table. Everything that LLVM
/// knows, such as the width of pointers and the alignment of types, comes from LLVM instead.

#ifndef SLANG_LIB_CODEGEN_ARCHITECTURES_HPP
#define SLANG_LIB_CODEGEN_ARCHITECTURES_HPP

#include "slang/codegen/target_cpu.hpp"

#include <llvm/TargetParser/Triple.h>

#include <cstdint>

namespace slang::codegen {

/// @brief The choices for one architecture.
struct Architecture {
  /// How a program names it in `target_has` and `@[target_feature]`; null for LLVM's own name.
  const char* name;
  /// The processor that code is for unless `--target-cpu` says more: one that every machine of the
  /// kind can stand in for.
  const char* baseline_cpu;
  const char* baseline_features; ///< What to add to that processor, such as `+neon`.
  const char* abi; ///< LLVM's name of the calling convention, or empty for its default.
  std::uint32_t cache_line_bytes; ///< The same as in the runtime's `target_constants.hpp`.
  SupportLevel support;           ///< How well it is tested.
};

/// @brief Looks up the choices for a target.
/// @param triple The target.
/// @return They; for an architecture that is not in the table, what is most likely right.
[[nodiscard]] const Architecture& architecture_of(const llvm::Triple& triple);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_ARCHITECTURES_HPP
