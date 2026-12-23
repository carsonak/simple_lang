/// @file
/// @brief What the processor can do, for functions made for certain processors.

#include "slang/runtime/rt_os.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>
#include <utility>
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#elif defined(__aarch64__) && defined(__linux__)
#include <asm/hwcap.h>
#include <sys/auxv.h>
#else
// Other processors are not asked.
#endif

namespace {

/// @brief Bit positions for cached runtime CPU feature detection.
enum class CpuFeature : uint32_t {
  Sse = 0,
  Sse2,
  Sse3,
  Ssse3,
  Sse41,
  Sse42,
  Popcnt,
  Aes,
  Pclmul,
  Avx,
  Avx2,
  Fma,
  Bmi1,
  Bmi2,
  Lzcnt,
  Sha,
  Avx512f,
  Avx512bw,
  Avx512vl,
  Vaes,
  Vpclmulqdq,
  Neon,
  Pmull,
  Sha2,
  Sha3,
  Crc,
  Dotprod,
  Sve,
  Sve2,
};

/// @brief The bit of a feature in detect_cpu_features_once().
/// @param feature The feature.
/// @return A mask with this bit.
constexpr uint64_t bit_of(CpuFeature feature) noexcept {
  return uint64_t{1} << std::to_underlying(feature);
}

/// @brief A feature and the name that programs ask for.
struct NamedCpuFeature {
  std::string_view name; ///< As in `cpu_has("avx2")`.
  CpuFeature feature;    ///< The feature.
};

/// @brief Every feature that slang_rt_cpu_has() knows.
constexpr auto kCpuFeatures = std::to_array<NamedCpuFeature>({
    {.name = "sse", .feature = CpuFeature::Sse},
    {.name = "sse2", .feature = CpuFeature::Sse2},
    {.name = "sse3", .feature = CpuFeature::Sse3},
    {.name = "ssse3", .feature = CpuFeature::Ssse3},
    {.name = "sse4.1", .feature = CpuFeature::Sse41},
    {.name = "sse4.2", .feature = CpuFeature::Sse42},
    {.name = "popcnt", .feature = CpuFeature::Popcnt},
    {.name = "aes", .feature = CpuFeature::Aes},
    {.name = "pclmul", .feature = CpuFeature::Pclmul},
    {.name = "avx", .feature = CpuFeature::Avx},
    {.name = "avx2", .feature = CpuFeature::Avx2},
    {.name = "fma", .feature = CpuFeature::Fma},
    {.name = "bmi1", .feature = CpuFeature::Bmi1},
    {.name = "bmi2", .feature = CpuFeature::Bmi2},
    {.name = "lzcnt", .feature = CpuFeature::Lzcnt},
    {.name = "sha", .feature = CpuFeature::Sha},
    {.name = "avx512f", .feature = CpuFeature::Avx512f},
    {.name = "avx512bw", .feature = CpuFeature::Avx512bw},
    {.name = "avx512vl", .feature = CpuFeature::Avx512vl},
    {.name = "vaes", .feature = CpuFeature::Vaes},
    {.name = "vpclmulqdq", .feature = CpuFeature::Vpclmulqdq},
    {.name = "neon", .feature = CpuFeature::Neon},
    {.name = "pmull", .feature = CpuFeature::Pmull},
    {.name = "sha2", .feature = CpuFeature::Sha2},
    {.name = "sha3", .feature = CpuFeature::Sha3},
    {.name = "crc", .feature = CpuFeature::Crc},
    {.name = "dotprod", .feature = CpuFeature::Dotprod},
    {.name = "sve", .feature = CpuFeature::Sve},
    {.name = "sve2", .feature = CpuFeature::Sve2},
});

/// @brief Probes hardware CPU feature flags once and caches them as a bitmask.
/// @return Bitmask indexed by CpuFeature.
uint64_t detect_cpu_features_once() noexcept {
  uint64_t mask = 0;
  [[maybe_unused]] const auto set = [&](CpuFeature feature) {
    mask |= bit_of(feature);
  };
#if defined(__x86_64__) || defined(__i386__)
  unsigned int eax = 0, ebx = 0, ecx = 0, edx = 0;
  const unsigned int max_leaf = __get_cpuid_max(0, nullptr);
  bool os_avx = false;
  bool os_avx512 = false;
  if (max_leaf >= 1 && __get_cpuid(1, &eax, &ebx, &ecx, &edx) != 0) {
    if ((edx & (1U << 25)) != 0)
      set(CpuFeature::Sse);
    if ((edx & (1U << 26)) != 0)
      set(CpuFeature::Sse2);
    if ((ecx & (1U << 0)) != 0)
      set(CpuFeature::Sse3);
    if ((ecx & (1U << 1)) != 0)
      set(CpuFeature::Pclmul);
    if ((ecx & (1U << 9)) != 0)
      set(CpuFeature::Ssse3);
    if ((ecx & (1U << 19)) != 0)
      set(CpuFeature::Sse41);
    if ((ecx & (1U << 20)) != 0)
      set(CpuFeature::Sse42);
    if ((ecx & (1U << 23)) != 0)
      set(CpuFeature::Popcnt);
    if ((ecx & (1U << 25)) != 0)
      set(CpuFeature::Aes);
    const bool osxsave = (ecx & (1U << 27)) != 0;
    const bool avx_hw = (ecx & (1U << 28)) != 0;
    if (osxsave && avx_hw) {
      uint32_t xcr0_lo = 0, xcr0_hi = 0;
      // NOLINTNEXTLINE(portability-no-assembler): the intrinsic needs the feature it asks about
      __asm__ volatile("xgetbv" : "=a"(xcr0_lo), "=d"(xcr0_hi) : "c"(0));
      os_avx = (xcr0_lo & 0x6U) == 0x6U;
      os_avx512 = os_avx && ((xcr0_lo & 0xE0U) == 0xE0U);
    }
    if (os_avx) {
      set(CpuFeature::Avx);
      if ((ecx & (1U << 12)) != 0)
        set(CpuFeature::Fma);
    }
  }
  if (max_leaf >= 7) {
    __cpuid_count(7, 0, eax, ebx, ecx, edx);
    if ((ebx & (1U << 3)) != 0)
      set(CpuFeature::Bmi1);
    if (os_avx && (ebx & (1U << 5)) != 0)
      set(CpuFeature::Avx2);
    if ((ebx & (1U << 8)) != 0)
      set(CpuFeature::Bmi2);
    if ((ebx & (1U << 29)) != 0)
      set(CpuFeature::Sha);
    if (os_avx512) {
      if ((ebx & (1U << 16)) != 0)
        set(CpuFeature::Avx512f);
      if ((ebx & (1U << 30)) != 0)
        set(CpuFeature::Avx512bw);
      if ((ebx & (1U << 31)) != 0)
        set(CpuFeature::Avx512vl);
    }
    if (os_avx && (ecx & (1U << 9)) != 0)
      set(CpuFeature::Vaes);
    if (os_avx && (ecx & (1U << 10)) != 0)
      set(CpuFeature::Vpclmulqdq);
  }
  const unsigned int max_ext = __get_cpuid_max(0x80000000U, nullptr);
  if (max_ext >= 0x80000001U && __get_cpuid(0x80000001U, &eax, &ebx, &ecx, &edx) != 0) {
    if ((ecx & (1U << 5)) != 0)
      set(CpuFeature::Lzcnt);
  }
#elif defined(__aarch64__) && defined(__linux__)
  const unsigned long hwcap = ::getauxval(AT_HWCAP);
  set(CpuFeature::Neon);
#ifdef HWCAP_AES
  if ((hwcap & HWCAP_AES) != 0)
    set(CpuFeature::Aes);
#endif
#ifdef HWCAP_PMULL
  if ((hwcap & HWCAP_PMULL) != 0)
    set(CpuFeature::Pmull);
#endif
#ifdef HWCAP_SHA2
  if ((hwcap & HWCAP_SHA2) != 0)
    set(CpuFeature::Sha2);
#endif
#ifdef HWCAP_SHA3
  if ((hwcap & HWCAP_SHA3) != 0)
    set(CpuFeature::Sha3);
#endif
#ifdef HWCAP_CRC32
  if ((hwcap & HWCAP_CRC32) != 0)
    set(CpuFeature::Crc);
#endif
#ifdef HWCAP_ASIMDDP
  if ((hwcap & HWCAP_ASIMDDP) != 0)
    set(CpuFeature::Dotprod);
#endif
#ifdef HWCAP_SVE
  if ((hwcap & HWCAP_SVE) != 0)
    set(CpuFeature::Sve);
#endif
#if defined(AT_HWCAP2) && defined(HWCAP2_SVE2)
  const unsigned long hwcap2 = ::getauxval(AT_HWCAP2);
  if ((hwcap2 & HWCAP2_SVE2) != 0)
    set(CpuFeature::Sve2);
#endif
#else
  // Programs can ask only for features of the two above.
#endif
  return mask;
}

} // namespace

// Documented in rt_os.h.
/// @cond
extern "C" {

int32_t slang_rt_cpu_has(const char* name, int64_t len) {
  if (name == nullptr || len <= 0)
    return 0;
  static const uint64_t kMask = detect_cpu_features_once();
  const std::string_view feat(name, static_cast<std::size_t>(len));
  const auto* const known = std::ranges::find(kCpuFeatures, feat, &NamedCpuFeature::name);
  return known != kCpuFeatures.end() && (kMask & bit_of(known->feature)) != 0 ? 1 : 0;
}

} // extern "C"
/// @endcond
