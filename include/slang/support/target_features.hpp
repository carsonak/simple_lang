/// @file
/// @brief Canonical target CPU feature catalog and compile-time TargetInfo descriptor.

#ifndef SLANG_SUPPORT_TARGET_FEATURES_HPP
#define SLANG_SUPPORT_TARGET_FEATURES_HPP

#include "slang/support/spelling.hpp"

#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::support {

/// @brief Mapping from a canonical `simple_lang` target feature name to LLVM's subtarget feature.
struct TargetFeatureSpec {
    std::string_view name;      ///< Canonical feature name (e.g. `"aes"`, `"pclmul"`, `"bmi1"`, `"neon"`).
    std::string_view arch;      ///< Normalized architecture (`"x86_64"` or `"aarch64"`).
    std::string_view llvm_name; ///< Corresponding LLVM subtarget feature name (e.g. `"bmi"`, `"aes"`).
};

/// @brief Target architecture and compile-time enabled CPU features passed from driver/codegen to sema.
struct TargetInfo {
    std::string arch;               ///< Normalized architecture (`"x86_64"`, `"aarch64"`, etc.).
    std::set<std::string> features; ///< Canonical feature names enabled by `--target` / `--target-cpu`.
};

/// @brief Returns the full catalog of supported canonical target feature mappings.
/// @return Span of TargetFeatureSpec entries.
[[nodiscard]] std::span<const TargetFeatureSpec> all_target_features() noexcept;

/// @brief Returns baseline TargetInfo for the host architecture (used when no explicit target is given).
/// @return Host architecture with its mandatory baseline features.
[[nodiscard]] TargetInfo default_host_target_info();

/// @brief Tests whether @p name is a recognized canonical target feature name on any supported architecture.
/// @param name Feature name to query.
/// @return `true` if known.
[[nodiscard]] bool is_known_target_feature(std::string_view name) noexcept;

/// @brief Offers all known canonical target feature names to @p near for spelling hints.
/// @param near Spelling suggestion collector.
void offer_target_features(Closest& near);

/// @brief Looks up the LLVM subtarget feature name for @p canonical_name on architecture @p arch.
/// @param arch Normalized architecture (`"x86_64"`, `"aarch64"`).
/// @param canonical_name Canonical feature name.
/// @return LLVM feature name (without leading `+`), or `std::nullopt` if not applicable to @p arch.
[[nodiscard]] std::optional<std::string_view>
llvm_feature_for(std::string_view arch, std::string_view canonical_name) noexcept;

/// @brief Parses a comma-separated feature list from `@[target_feature("...")]`.
/// @param raw Raw attribute argument string (e.g. `"aes,pclmul"`).
/// @param bad_feature Receives the first unknown or empty feature token on failure.
/// @return Deduplicated vector of canonical feature names, or `std::nullopt` on error.
[[nodiscard]] std::optional<std::vector<std::string>>
parse_target_feature_list(std::string_view raw, std::string& bad_feature);

} // namespace slang::support

#endif // SLANG_SUPPORT_TARGET_FEATURES_HPP
