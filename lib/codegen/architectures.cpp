/// @file
/// @brief The table of architectures.

#include "architectures.hpp"

namespace slang::codegen {

const Architecture& architecture_of(const llvm::Triple& triple) {
  using enum SupportLevel;
  using llvm::Triple;
  static constexpr Architecture kX86_64{"x86_64", "x86-64", "", "", 64, Tested};
  static constexpr Architecture kAarch64{"aarch64", "generic", "", "", 128, Checked};
  // The x87 unit of older processors rounds differently from one optimization level to the next.
  static constexpr Architecture kX86{nullptr, "pentium4", "", "", 64, Checked};
  static constexpr Architecture kArm{nullptr, "generic", "+vfp3,+neon", "", 32, Checked};
  // Without the name of the convention, LLVM passes floats in integer registers.
  static constexpr Architecture kRiscv64{nullptr, "generic-rv64", "+m,+a,+f,+d,+c", "lp64d",
                                         64,      Untried};
  static constexpr Architecture kPowerPc64{nullptr, "generic", "", "", 128, Untried};
  static constexpr Architecture kSystemZ{nullptr, "generic", "", "", 256, Untried};
  static constexpr Architecture kMips{nullptr, "generic", "", "", 32, Untried};
  static constexpr Architecture kOther{nullptr, "generic", "", "", 64, Untried};
  switch (triple.getArch()) {
  case Triple::x86_64:
    return kX86_64;
  case Triple::aarch64:
    return kAarch64;
  case Triple::x86:
    return kX86;
  case Triple::arm:
    return triple.getSubArch() == Triple::ARMSubArch_v7 ? kArm : kOther;
  case Triple::riscv64:
    return kRiscv64;
  case Triple::ppc64:
  case Triple::ppc64le:
    return kPowerPc64;
  case Triple::systemz:
    return kSystemZ;
  case Triple::mips:
  case Triple::mipsel:
  case Triple::mips64:
  case Triple::mips64el:
    return kMips;
  default:
    return kOther;
  }
}

} // namespace slang::codegen
