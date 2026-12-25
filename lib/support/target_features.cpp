/// @file
/// @brief Implementation of canonical target feature tables and parsers.

#include "slang/support/target_features.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <set>

namespace slang::support {

namespace {

/// @brief Supported x86-64 and AArch64 canonical target features mapped to LLVM subtarget features.
constexpr std::array<TargetFeatureSpec, 30> kFeatures{{
    // x86-64
    {"sse", "x86_64", "sse"},
    {"sse2", "x86_64", "sse2"},
    {"sse3", "x86_64", "sse3"},
    {"ssse3", "x86_64", "ssse3"},
    {"sse4.1", "x86_64", "sse4.1"},
    {"sse4.2", "x86_64", "sse4.2"},
    {"popcnt", "x86_64", "popcnt"},
    {"aes", "x86_64", "aes"},
    {"pclmul", "x86_64", "pclmul"},
    {"avx", "x86_64", "avx"},
    {"avx2", "x86_64", "avx2"},
    {"fma", "x86_64", "fma"},
    {"bmi1", "x86_64", "bmi"},
    {"bmi2", "x86_64", "bmi2"},
    {"lzcnt", "x86_64", "lzcnt"},
    {"sha", "x86_64", "sha"},
    {"avx512f", "x86_64", "avx512f"},
    {"avx512bw", "x86_64", "avx512bw"},
    {"avx512vl", "x86_64", "avx512vl"},
    {"vaes", "x86_64", "vaes"},
    {"vpclmulqdq", "x86_64", "vpclmulqdq"},
    // AArch64
    {"neon", "aarch64", "neon"},
    {"aes", "aarch64", "aes"},
    {"pmull", "aarch64", "aes"},
    {"sha2", "aarch64", "sha2"},
    {"sha3", "aarch64", "sha3"},
    {"crc", "aarch64", "crc"},
    {"dotprod", "aarch64", "dotprod"},
    {"sve", "aarch64", "sve"},
    {"sve2", "aarch64", "sve2"},
}};

/// @brief Trims leading and trailing ASCII whitespace from @p sv.
/// @param sv Input view.
/// @return Trimmed view.
std::string_view trim_ascii(std::string_view sv) noexcept {
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())) != 0)
    sv.remove_prefix(1);
  while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())) != 0)
    sv.remove_suffix(1);
  return sv;
}

} // namespace

std::span<const TargetFeatureSpec> all_target_features() noexcept {
  return kFeatures;
}

TargetInfo default_host_target_info() {
#if defined(__aarch64__) || defined(_M_ARM64)
  return TargetInfo{.arch = "aarch64", .features = {"neon"}, .is_c_char_signed = CHAR_MIN < 0};
#else
  return TargetInfo{.arch = "x86_64", .features = {"sse", "sse2"}};
#endif
}

std::optional<std::uint32_t> target_value(const TargetInfo& target,
                                          std::string_view name) noexcept {
  if (name == "pointer_bits")
    return target.pointer_bits;
  // Without vectors LLVM takes them apart, and a program needs a length for which it compiles.
  if (name == "vector_bytes")
    return std::max(target.vector_bytes, 16U);
  if (name == "cache_line_bytes")
    return target.cache_line_bytes;
  if (name == "is_little_endian")
    return target.is_little_endian ? 1 : 0;
  return std::nullopt;
}

std::optional<CInteger> c_integer(const TargetInfo& target, std::string_view name) noexcept {
  constexpr std::uint32_t kCharBits = 8;
  if (name == "__c_char")
    return CInteger{.bits = kCharBits, .is_signed = target.is_c_char_signed};
  if (name == "__c_int" || name == "__c_uint")
    return CInteger{.bits = target.c_int_bits, .is_signed = name == "__c_int"};
  if (name == "__c_long" || name == "__c_ulong")
    return CInteger{.bits = target.c_long_bits, .is_signed = name == "__c_long"};
  return std::nullopt;
}

bool is_known_target_feature(std::string_view name) noexcept {
  return std::ranges::any_of(kFeatures,
                             [name](const TargetFeatureSpec& s) { return s.name == name; });
}

void offer_target_features(Closest& near) {
  for (const TargetFeatureSpec& s : kFeatures)
    near.offer(s.name);
}

std::optional<std::string_view> llvm_feature_for(std::string_view arch,
                                                 std::string_view canonical_name) noexcept {
  for (const TargetFeatureSpec& s : kFeatures) {
    if (s.arch == arch && s.name == canonical_name)
      return s.llvm_name;
  }
  return std::nullopt;
}

std::optional<std::vector<std::string>> parse_target_feature_list(std::string_view raw,
                                                                  std::string& bad_feature) {
  bad_feature.clear();
  if (trim_ascii(raw).empty())
    return std::nullopt;
  std::vector<std::string> out;
  std::set<std::string> seen;
  std::size_t pos = 0;
  while (pos <= raw.size()) {
    const std::size_t comma = raw.find(',', pos);
    const std::string_view part = trim_ascii(
        comma == std::string_view::npos ? raw.substr(pos) : raw.substr(pos, comma - pos));
    if (part.empty() || !is_known_target_feature(part)) {
      bad_feature = std::string(part);
      return std::nullopt;
    }
    if (seen.emplace(part).second)
      out.emplace_back(part);
    if (comma == std::string_view::npos)
      break;
    pos = comma + 1;
  }
  return out;
}

} // namespace slang::support
