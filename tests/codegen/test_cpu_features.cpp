/// @file
/// @brief The processor features that `cpu_has` finds while a program runs, against those that LLVM
///        finds. A name that only the compiler knows would otherwise always count as missing.

#include "slang/runtime/rt_os.h"
#include "slang/support/target_features.hpp"

#include <catch2/catch_test_macros.hpp>
#include <llvm/ADT/StringMap.h>
#include <llvm/TargetParser/Host.h>

#include <cstdint>
#include <string>

namespace {

TEST_CASE("The runtime finds the same processor features as LLVM", "[codegen][runtime]") {
  const llvm::StringMap<bool> found_by_llvm = llvm::sys::getHostCPUFeatures();
  const std::string arch = slang::support::default_host_target_info().arch;

  int compared = 0;
  for (const auto& feature : slang::support::all_target_features()) {
    const auto entry = found_by_llvm.find(feature.llvm_name);
    // LLVM looks at only some of the features of AArch64.
    if (feature.arch != arch || entry == found_by_llvm.end())
      continue;

    INFO("feature " << feature.name);
    const std::int32_t found =
        slang_rt_cpu_has(feature.name.data(), static_cast<std::int64_t>(feature.name.size()));
    CHECK((found != 0) == entry->getValue());
    ++compared;
  }
  CHECK(compared > 0);
}

} // namespace
