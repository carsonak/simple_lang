/// @file
/// @brief Implementation of the host TargetMachine.

#include "target_machine.hpp"

#include "architectures.hpp"

#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <llvm/Analysis/TargetTransformInfo.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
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
  const Architecture& known = architecture_of(triple);
  return {known.baseline_cpu, known.baseline_features};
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

/// @brief Makes the TargetMachine of the chosen target for a processor.
/// @param cpu The processor.
/// @param level Optimisation level, which sets how hard code generation tries.
/// @param options Options such as where stack sizes are written.
/// @return The machine, or why LLVM could not make one.
std::expected<std::unique_ptr<llvm::TargetMachine>, std::string>
make_machine_for(const TargetCpu& cpu, OptLevel level, const llvm::TargetOptions& options = {}) {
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
  sections.MCOptions.ABIName = architecture_of(triple).abi;
  std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(
      triple, cpu.name, cpu.features, sections, llvm::Reloc::PIC_, std::nullopt, cg_opt));
  if (tm == nullptr)
    return std::unexpected(std::string("failed to create LLVM TargetMachine"));
  return tm;
}

/// @brief Asks LLVM for the widest vector that is worth using on the processor. That can be less
///        than the widest it has, where wider ones slow the whole processor down.
/// @param machine The target with its processor.
/// @return Bytes; 0 without vectors.
std::uint32_t widest_vector_bytes(const llvm::TargetMachine& machine) {
  // LLVM answers for a function, since each may have features of its own.
  llvm::LLVMContext context;
  llvm::Module module("", context);
  module.setDataLayout(machine.createDataLayout());
  module.setTargetTriple(machine.getTargetTriple());
  auto* const type = llvm::FunctionType::get(llvm::Type::getVoidTy(context), false);
  const llvm::Function* const function =
      llvm::Function::Create(type, llvm::GlobalValue::ExternalLinkage, "", module);
  const llvm::TypeSize bits = machine.getTargetTransformInfo(*function).getRegisterBitWidth(
      llvm::TargetTransformInfo::RGK_FixedWidthVector);
  return static_cast<std::uint32_t>(bits.getFixedValue() / 8);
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
  chosen_triple() = triple.str();
  return {};
}

std::string target_triple() {
  return chosen_triple();
}

SupportLevel support_level() {
  const llvm::Triple triple(chosen_triple());
  // The runtime is for Linux only, and so is every test.
  return triple.isOSLinux() ? architecture_of(triple).support : SupportLevel::Untried;
}

std::uint32_t pointer_bits() {
  return llvm::Triple(chosen_triple()).getArchPointerBitWidth();
}

unsigned baseline_vector_bits() {
  const auto machine = make_machine_for(default_cpu(), OptLevel::O0);
  return machine ? widest_vector_bytes(**machine) * 8 : 0;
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

/// @brief Tells whether plain `char` has a sign in the C of a system.
/// @param triple The system.
/// @return `true` when it does.
static bool is_c_char_signed(const llvm::Triple& triple) {
  if (triple.isOSDarwin() || triple.isOSWindows())
    return true;
  return !triple.isAArch64() && !triple.isARM() && !triple.isThumb() && !triple.isPPC() &&
         !triple.isRISCV() && !triple.isSystemZ() && triple.getArch() != llvm::Triple::hexagon &&
         triple.getArch() != llvm::Triple::msp430;
}

/// @brief Finds the width of `long` in the C of a system.
/// @param triple The system.
/// @param pointer_bits The width of its addresses.
/// @return As many bits as an address has, but 32 on Windows and at least 32.
static std::uint32_t c_long_bits(const llvm::Triple& triple, std::uint32_t pointer_bits) {
  constexpr std::uint32_t kFewest = 32;
  if (triple.isOSWindows() && !triple.isWindowsCygwinEnvironment())
    return kFewest;
  return std::max(kFewest, pointer_bits);
}

support::TargetInfo current_target_info() {
  init_target_once();
  const llvm::Triple triple(chosen_triple());
  const Architecture& known = architecture_of(triple);
  support::TargetInfo out;
  out.arch = known.name != nullptr ? known.name : std::string(triple.getArchName());
  out.cache_line_bytes = known.cache_line_bytes;
  out.is_c_char_signed = is_c_char_signed(triple);
  if (const auto machine = make_target_machine(OptLevel::O0)) {
    const llvm::DataLayout layout = (*machine)->createDataLayout();
    out.pointer_bits = layout.getPointerSizeInBits();
    out.is_little_endian = layout.isLittleEndian();
    out.vector_bytes = widest_vector_bytes(**machine);
    out.c_int_bits = triple.isArch16Bit() ? 16 : 32;
    out.c_long_bits = c_long_bits(triple, out.pointer_bits);
  }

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
  return make_machine_for(target_cpu(), level, options);
}

} // namespace slang::codegen
