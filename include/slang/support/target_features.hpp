/// @file
/// @brief Canonical target CPU feature catalog and compile-time TargetInfo descriptor.

#ifndef SLANG_SUPPORT_TARGET_FEATURES_HPP
#define SLANG_SUPPORT_TARGET_FEATURES_HPP

#include "slang/support/spelling.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::support {

/// @brief Mapping from a canonical `simple_lang` target feature name to LLVM's subtarget feature.
struct TargetFeatureSpec {
  std::string_view name; ///< Canonical feature name (e.g. `"aes"`, `"pclmul"`, `"bmi1"`, `"neon"`).
  std::string_view arch; ///< Normalized architecture (`"x86_64"` or `"aarch64"`).
  std::string_view
      llvm_name; ///< Corresponding LLVM subtarget feature name (e.g. `"bmi"`, `"aes"`).
};

/// @brief What the language has to know about the system that a program is compiled for.
///
/// The code generator fills it in for `--target` and `--target-cpu`, see current_target_info(). All
/// who need such a number take it from here, so that nothing assumes the machine that runs the
/// compiler.
struct TargetInfo {
  std::string arch; ///< Normalized architecture (`"x86_64"`, `"aarch64"`, etc.).
  std::set<std::string>
      features; ///< Canonical feature names enabled by `--target` / `--target-cpu`.
  std::uint32_t pointer_bits = 64;     ///< Width of an address, and so of `usize` and `isize`.
  std::uint32_t vector_bytes = 16;     ///< Widest vector that one instruction works on; 0 for none.
  std::uint32_t cache_line_bytes = 64; ///< What two processor cores pass between them at once.
  bool is_little_endian = true;        ///< The lowest byte of a number comes first in memory.
  std::uint32_t c_int_bits = 32;       ///< Width of `int` in C.
  std::uint32_t c_long_bits = 64;      ///< Width of `long` in C.
  bool is_c_char_signed = true;        ///< Whether plain `char` has a sign in C.
};

/// @brief Finds a number about the target that a program may use, through `std.target`.
/// @param target The target.
/// @param name `pointer_bits`, `vector_bytes`, `cache_line_bytes` or `is_little_endian`.
/// @return Its value, 0 or 1 for a yes or no; nothing for another name.
[[nodiscard]] std::optional<std::uint32_t> target_value(const TargetInfo& target,
                                                        std::string_view name) noexcept;

/// @brief An integer type of C.
struct CInteger {
  std::uint32_t bits = 0; ///< Its width.
  bool is_signed = false; ///< Whether it has a sign.
};

/// @brief Finds an integer type of C whose width or sign differs between systems, for `std.c`.
/// @param target The target.
/// @param name `__c_char`, `__c_int`, `__c_uint`, `__c_long` or `__c_ulong`.
/// @return The type; nothing for another name.
[[nodiscard]] std::optional<CInteger> c_integer(const TargetInfo& target,
                                                std::string_view name) noexcept;

/// @brief Returns the full catalog of supported canonical target feature mappings.
/// @return Span of TargetFeatureSpec entries.
[[nodiscard]] std::span<const TargetFeatureSpec> all_target_features() noexcept;

/// @brief Returns baseline TargetInfo for the host architecture (used when no explicit target is
/// given).
/// @return Host architecture with its mandatory baseline features.
[[nodiscard]] TargetInfo default_host_target_info();

/// @brief Tests whether @p name is a recognized canonical target feature name on any supported
/// architecture.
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
