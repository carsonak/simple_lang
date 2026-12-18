/// @file
/// @brief Implementation of the host TargetMachine.

#include "target_machine.hpp"

#include "slang/support/format.hpp"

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
    std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(
        triple, "generic", "", sections, llvm::Reloc::PIC_, std::nullopt, cg_opt));
    if (tm == nullptr)
        return std::unexpected(std::string("failed to create LLVM TargetMachine"));
    return tm;
}

} // namespace slang::codegen
