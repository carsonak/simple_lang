/// @file
/// @brief Implementation of the host TargetMachine.

#include "target_machine.hpp"

#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <llvm/MC/MCSubtargetInfo.h>
#include <llvm/TargetParser/SubtargetFeature.h>

#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include <mutex>

namespace slang::codegen {

void init_target_once()
{
    static std::once_flag flag;
    std::call_once(flag, []() {
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::InitializeNativeTargetAsmParser();
    });
}

namespace {

/// @brief The default processor: a baseline every machine of the host's kind runs.
/// @return Its name and no extra features.
TargetCpu default_cpu()
{
    const llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
    return {triple.getArch() == llvm::Triple::x86_64 ? "x86-64" : "generic", ""};
}

/// @brief The choice of select_target_cpu(); written before any thread reads it.
TargetCpu& chosen()
{
    static TargetCpu cpu = default_cpu();
    return cpu;
}

/// @brief The features of this machine's processor, as LLVM spells them.
/// @return Such as `+avx2,+bmi2,-avx512f`.
std::string host_features()
{
    llvm::SubtargetFeatures features;
    for (const auto& [name, on] : llvm::sys::getHostCPUFeatures())
        features.AddFeature(name, on);
    return features.getString();
}

} // namespace

std::expected<void, std::string> select_target_cpu(const std::string& name)
{
    if (name.empty()) {
        chosen() = default_cpu();
        return {};
    }
    if (name == "native") {
        chosen() = {std::string(llvm::sys::getHostCPUName()), host_features()};
        return {};
    }
    init_target_once();
    const llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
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
                         : support::format("unknown CPU '{}' for {}; {}", name,
                                           triple.str(), hint));
    }
    chosen() = {name, ""};
    return {};
}

TargetCpu target_cpu()
{
    return chosen();
}

std::expected<std::unique_ptr<llvm::TargetMachine>, std::string>
make_target_machine(OptLevel level, const llvm::TargetOptions& options)
{
    init_target_once();
    const llvm::Triple triple(llvm::sys::getDefaultTargetTriple());
    std::string err;
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (target == nullptr)
        return std::unexpected(support::format("LLVM target lookup failed: {}", err));

    auto cg_opt = llvm::CodeGenOptLevel::None;
    switch (level) {
    case OptLevel::O0: cg_opt = llvm::CodeGenOptLevel::None; break;
    case OptLevel::O1: cg_opt = llvm::CodeGenOptLevel::Less; break;
    case OptLevel::O2: cg_opt = llvm::CodeGenOptLevel::Default; break;
    case OptLevel::O3: cg_opt = llvm::CodeGenOptLevel::Aggressive; break;
    }
    // One section per function and per global, so that the linker can drop
    // what nothing calls, such as the unused part of std.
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
