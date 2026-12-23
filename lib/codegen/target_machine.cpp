/// @file
/// @brief Implementation of the host TargetMachine.

#include "target_machine.hpp"

#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <llvm/MC/MCSubtargetInfo.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/SubtargetFeature.h>
#include <llvm/TargetParser/Triple.h>

#include <mutex>
#include <set>
#include <string_view>

namespace slang::codegen {

void init_target_once() {
  static std::once_flag flag;
  std::call_once(flag, []() {
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();
  });
}

namespace {

/// @brief The chosen triple; written before any thread reads it.
std::string& chosen_triple() {
  static std::string triple = llvm::sys::getDefaultTargetTriple();
  return triple;
}

/// @brief The default processor: a baseline every machine of the target's kind runs.
/// @return Its name and no extra features.
TargetCpu default_cpu() {
  const llvm::Triple triple(chosen_triple());
  return {triple.getArch() == llvm::Triple::x86_64 ? "x86-64" : "generic", ""};
}

/// @brief Registers every target LLVM was built with, once per process.
void init_all_targets_once() {
  static std::once_flag flag;
  std::call_once(flag, []() {
    llvm::InitializeAllTargetInfos();
    llvm::InitializeAllTargets();
    llvm::InitializeAllTargetMCs();
    llvm::InitializeAllAsmPrinters();
    llvm::InitializeAllAsmParsers();
  });
}

/// @brief The choice of select_target_cpu(); written before any thread reads it.
TargetCpu& chosen() {
  static TargetCpu cpu = default_cpu();
  return cpu;
}

/// @brief The features of this machine's processor, as LLVM spells them.
/// @return Such as `+avx2,+bmi2,-avx512f`.
std::string host_features() {
  llvm::SubtargetFeatures features;
  for (const auto& [name, on] : llvm::sys::getHostCPUFeatures())
    features.AddFeature(name, on);
  return features.getString();
}

} // namespace

std::expected<void, std::string> select_target(const std::string& triple_name) {
  if (triple_name.empty()) {
    chosen_triple() = llvm::sys::getDefaultTargetTriple();
    return {};
  }
  init_all_targets_once();
  const llvm::Triple triple(llvm::Triple::normalize(triple_name));
  std::string err;
  if (llvm::TargetRegistry::lookupTarget(triple, err) == nullptr) {
    support::Closest near(triple.getArchName());
    for (const auto& target : llvm::TargetRegistry::targets())
      near.offer(target.getName());
    const std::string hint = near.hint();
    return std::unexpected(
        support::format("unknown target '{}'{}{}", triple_name, hint.empty() ? "" : "; ", hint));
  }
  if (!triple.isArch64Bit())
    return std::unexpected(support::format(
        "'{}' is a 32-bit system; simple_lang makes code for 64-bit systems only so far",
        triple_name));
  chosen_triple() = triple.str();
  return {};
}

std::string target_triple() {
  return chosen_triple();
}

unsigned baseline_vector_bits() {
  switch (llvm::Triple(chosen_triple()).getArch()) {
  case llvm::Triple::x86_64:
  case llvm::Triple::aarch64:
  case llvm::Triple::ppc64le:
    return 128;
  default:
    return 0;
  }
}

bool targets_host() {
  // The vendor makes no difference: `x86_64-linux-gnu` is a machine that calls itself
  // `x86_64-pc-linux-gnu` as well.
  const llvm::Triple chosen_system(chosen_triple());
  const llvm::Triple host(llvm::sys::getDefaultTargetTriple());
  return chosen_system.getArch() == host.getArch() &&
         chosen_system.getSubArch() == host.getSubArch() && chosen_system.getOS() == host.getOS() &&
         chosen_system.getEnvironment() == host.getEnvironment();
}

std::expected<void, std::string> select_target_cpu(const std::string& name) {
  if (name.empty()) {
    chosen() = default_cpu();
    return {};
  }
  if (name == "native") {
    if (!targets_host())
      return std::unexpected(
          std::string("'native' names this machine's processor, but the target is another system"));
    chosen() = {std::string(llvm::sys::getHostCPUName()), host_features()};
    return {};
  }
  init_target_once();
  const llvm::Triple triple(chosen_triple());
  std::string err;
  const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, err);
  if (target == nullptr)
    return std::unexpected(support::format("LLVM target lookup failed: {}", err));
  const std::unique_ptr<llvm::MCSubtargetInfo> info(
      target->createMCSubtargetInfo(triple.str(), "", ""));
  if (info == nullptr || !info->isCPUStringValid(name)) {
    support::Closest near(name);
    if (info != nullptr)
      for (const llvm::SubtargetSubTypeKV& kv : info->getAllProcessorDescriptions())
        near.offer(kv.Key);
    near.offer("native");
    const std::string hint = near.hint();
    return std::unexpected(
        hint.empty() ? support::format("unknown CPU '{}' for {}", name, triple.str())
                     : support::format("unknown CPU '{}' for {}; {}", name, triple.str(), hint));
  }
  chosen() = {name, ""};
  return {};
}

TargetCpu target_cpu() {
  return chosen();
}

support::TargetInfo current_target_info() {
  init_target_once();
  const llvm::Triple triple(chosen_triple());
  support::TargetInfo out;
  if (triple.getArch() == llvm::Triple::x86_64)
    out.arch = "x86_64";
  else if (triple.getArch() == llvm::Triple::aarch64)
    out.arch = "aarch64";
  else
    out.arch = std::string(triple.getArchName());

  std::string err;
  const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, err);
  if (target == nullptr) {
    init_all_targets_once();
    target = llvm::TargetRegistry::lookupTarget(triple, err);
  }
  if (target == nullptr)
    return out;

  const TargetCpu cpu = target_cpu();
  const std::unique_ptr<llvm::MCSubtargetInfo> info(
      target->createMCSubtargetInfo(triple.str(), cpu.name, cpu.features));
  if (info == nullptr)
    return out;

  std::set<std::string_view> enabled_llvm;
  for (const llvm::SubtargetFeatureKV& kv : info->getEnabledProcessorFeatures()) {
    enabled_llvm.insert(kv.Key);
  }
  for (const support::TargetFeatureSpec& spec : support::all_target_features()) {
    if (spec.arch == out.arch && enabled_llvm.contains(spec.llvm_name))
      out.features.emplace(spec.name);
  }
  return out;
}

std::expected<std::unique_ptr<llvm::TargetMachine>, std::string>
make_target_machine(OptLevel level, const llvm::TargetOptions& options) {
  init_target_once();
  const llvm::Triple triple(chosen_triple());
  std::string err;
  const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, err);
  if (target == nullptr)
    return std::unexpected(support::format("LLVM target lookup failed: {}", err));

  auto cg_opt = llvm::CodeGenOptLevel::None;
  switch (level) {
  case OptLevel::O0:
    cg_opt = llvm::CodeGenOptLevel::None;
    break;
  case OptLevel::O1:
    cg_opt = llvm::CodeGenOptLevel::Less;
    break;
  case OptLevel::O2:
    cg_opt = llvm::CodeGenOptLevel::Default;
    break;
  case OptLevel::O3:
    cg_opt = llvm::CodeGenOptLevel::Aggressive;
    break;
  }
  // One section per function and per global, so that the linker can drop what nothing calls, such
  // as the unused part of std.
  llvm::TargetOptions sections = options;
  sections.FunctionSections = true;
  sections.DataSections = true;
  const TargetCpu cpu = target_cpu();
  std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(
      triple, cpu.name, cpu.features, sections, llvm::Reloc::PIC_, std::nullopt, cg_opt));
  if (tm == nullptr)
    return std::unexpected(std::string("failed to create LLVM TargetMachine"));
  return tm;
}

} // namespace slang::codegen
