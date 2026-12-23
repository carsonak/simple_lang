/// @file
/// @brief What the compiler knows about each architecture.

#include "chosen_target.hpp"
#include "target_constants.hpp"

#include "slang/codegen/target_cpu.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdint>

namespace slang::codegen {

TEST_CASE("Each target is described as it is", "[codegen][target]") {
  /// What is expected of one target.
  struct Expected {
    const char* triple;             ///< The target.
    const char* cpu;                ///< `--target-cpu`.
    const char* arch;               ///< TargetInfo::arch.
    std::uint32_t pointer_bits;     ///< TargetInfo::pointer_bits.
    std::uint32_t vector_bytes;     ///< TargetInfo::vector_bytes.
    std::uint32_t cache_line_bytes; ///< TargetInfo::cache_line_bytes.
    bool is_little_endian;          ///< TargetInfo::is_little_endian.
    SupportLevel support;           ///< support_level().
  };

  const Expected expected = GENERATE(values<Expected>({
      {"x86_64-linux-gnu", "", "x86_64", 64, 16, 64, true, SupportLevel::Tested},
      {"x86_64-linux-gnu", "x86-64-v3", "x86_64", 64, 32, 64, true, SupportLevel::Tested},
      {"aarch64-linux-gnu", "", "aarch64", 64, 16, 128, true, SupportLevel::Checked},
      {"i686-linux-gnu", "", "i686", 32, 16, 64, true, SupportLevel::Checked},
      {"armv7-linux-gnueabihf", "", "armv7", 32, 16, 32, true, SupportLevel::Checked},
      {"riscv64-linux-gnu", "", "riscv64", 64, 0, 64, true, SupportLevel::Untried},
      {"s390x-linux-gnu", "", "s390x", 64, 0, 256, false, SupportLevel::Untried},
      {"powerpc64le-linux-gnu", "", "powerpc64le", 64, 16, 128, true, SupportLevel::Untried},
  }));
  INFO(expected.triple << ' ' << expected.cpu);
  const ChosenTarget chosen(expected.triple, expected.cpu);
  const support::TargetInfo target = current_target_info();
  CHECK(target.arch == expected.arch);
  CHECK(target.pointer_bits == expected.pointer_bits);
  CHECK(pointer_bits() == expected.pointer_bits);
  CHECK(target.vector_bytes == expected.vector_bytes);
  CHECK(target.cache_line_bytes == expected.cache_line_bytes);
  CHECK(target.is_little_endian == expected.is_little_endian);
  CHECK(support_level() == expected.support);
}

TEST_CASE("Compiler and runtime agree on what they know about this machine", "[codegen][target]") {
  const support::TargetInfo target = current_target_info();
  CHECK(target.cache_line_bytes == rt::kCacheLineBytes);
  CHECK(target.pointer_bits == 8 * sizeof(void*));
}

} // namespace slang::codegen
