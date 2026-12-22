/// @file
/// @brief Validation and target-feature gating for `@[intrinsic("...")]` declarations.

#ifndef SLANG_LIB_SEMA_INTRINSICS_HPP
#define SLANG_LIB_SEMA_INTRINSICS_HPP

#include "module_analyzer.hpp"

#include <cstddef>
#include <optional>
#include <string_view>

namespace slang::sema {

/// @brief Architecture and feature requirement for a target-specific LLVM intrinsic.
struct IntrinsicTargetReq {
    std::string_view arch;     ///< Required target arch (`"x86_64"` or `"aarch64"`).
    std::string_view feature;  ///< Required canonical feature (`"aes"`, `"pclmul"`, `"pmull"`).
    std::string_view alt_feat; ///< Optional alternative feature satisfying @p feature (e.g. `"aes"` for `"pmull"` on AArch64).
};

/// @brief Returns whether @p name is a recognized `@[intrinsic("...")]` name.
/// @param name Intrinsic name string.
/// @return `true` if supported by sema and codegen.
[[nodiscard]] bool is_known_intrinsic(std::string_view name) noexcept;

/// @brief Returns whether calling `@[intrinsic(name)]` from @p caller_module requires `@[unsafe]`.
/// @param name Intrinsic name string.
/// @param caller_module Canonical module prefix of the caller (empty for user root module).
/// @return `true` when caller must be `@[unsafe]`.
[[nodiscard]] bool intrinsic_requires_unsafe(std::string_view name,
                                             std::string_view caller_module) noexcept;

/// @brief Returns target arch/feature requirements for target-specific intrinsics, if any.
/// @param name Intrinsic name string.
/// @return Requirement descriptor, or `std::nullopt` for portable intrinsics.
[[nodiscard]] std::optional<IntrinsicTargetReq>
intrinsic_target_req(std::string_view name) noexcept;

/// @brief Returns the zero-based parameter index that must be a compile-time `u8`/`i8` immediate.
/// @param name Intrinsic name string.
/// @return Parameter index for `ImmArg` intrinsics, or `std::nullopt`.
[[nodiscard]] std::optional<std::size_t>
intrinsic_imm_arg_index(std::string_view name) noexcept;

/// @brief Validates that @p sig has a well-typed signature for its `@[intrinsic("...")]` mark.
/// @param sema Owning semantic analyzer.
/// @param sig Resolved function signature (concrete or monomorphized).
/// @param intrinsic_name Name inside `@[intrinsic("...")]`.
/// @param span Source span of the declaration (or instantiation).
void validate_intrinsic_signature(ModuleAnalyzer& sema, const FnSig& sig,
                                  std::string_view intrinsic_name,
                                  source::SourceSpan span);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_INTRINSICS_HPP
