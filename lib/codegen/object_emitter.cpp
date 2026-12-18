/// @file
/// @brief Native `.o` object emission via LLVM 21 TargetMachine and AOT executable linking.

#include "slang/codegen/object_emitter.hpp"

#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"
#include "slang/support/process.hpp"

#include <llvm/IR/LegacyPassManager.h>
#include <llvm/IR/Module.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slang::codegen {

namespace {

/// @brief Initializes host LLVM target registration once per process.
void init_target_once()
{
    static std::once_flag flag;
    std::call_once(flag, []() {
        llvm::InitializeNativeTarget();
        llvm::InitializeNativeTargetAsmPrinter();
        llvm::InitializeNativeTargetAsmParser();
    });
}

/// @brief Names the compiler that links executables.
/// @return The one that built the runtime, because sanitizer libraries differ
///         between compilers; `c++` when it is not on this machine.
std::string native_linker_driver()
{
    const std::string built_with = SLANG_HOST_CXX;
    return ::access(built_with.c_str(), X_OK) == 0 ? built_with : "c++";
}

/// @brief Chooses the fastest linker that is installed.
/// @return `-fuse-ld=mold` or `-fuse-ld=lld` when `ld.mold` or `ld.lld` is in
///         `PATH`, else empty for the compiler's own. mold links a small
///         program in about half the time of `ld.bfd`, which is most of an
///         unoptimised build.
std::string fast_linker_flag()
{
    static const std::string chosen = [] {
        const char* path = std::getenv("PATH");
        if (path == nullptr)
            return std::string();
        for (const std::string_view linker : {"mold", "lld"}) {
            std::string_view dirs = path;
            while (!dirs.empty()) {
                const auto end = std::min(dirs.find(':'), dirs.size());
                const std::filesystem::path candidate =
                    std::filesystem::path(dirs.substr(0, end)) /
                    ("ld." + std::string(linker));
                if (::access(candidate.c_str(), X_OK) == 0)
                    return "-fuse-ld=" + std::string(linker);
                dirs.remove_prefix(std::min(dirs.size(), end + 1));
            }
        }
        return std::string();
    }();
    return chosen;
}

/// @brief Runs a program that should print nothing and succeed.
/// @param args Program, searched in `PATH`, and its arguments.
/// @return Empty expected when it exits with status 0, or what went wrong.
std::expected<void, std::string> run_program(std::vector<std::string> args)
{
    const std::string name = args.front();
    const auto result =
        support::run_process(support::ProcessRequest{.args = std::move(args)});
    if (!result)
        return std::unexpected(result.error());
    if (!result->succeeded()) {
        return std::unexpected(support::format("'{}' failed: {}\n{}", name,
                                               result->describe(),
                                               result->out + result->err));
    }
    return {};
}

} // namespace

std::expected<void, std::string>
emit_object_file(llvm::Module& module, const std::filesystem::path& obj_path,
                 OptLevel opt_level, support::Logger* logger,
                 const std::filesystem::path& stack_usage)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "emit_object_file");
    init_target_once();

    const std::string triple_str = llvm::sys::getDefaultTargetTriple();
    const llvm::Triple triple(triple_str);
    module.setTargetTriple(triple);

    std::string err;
    const llvm::Target* target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (target == nullptr)
        return std::unexpected(support::format("LLVM target lookup failed: {}", err));

    llvm::TargetOptions opts;
    opts.StackUsageOutput = stack_usage.string();
    auto cg_opt = llvm::CodeGenOptLevel::None;
    switch (opt_level) {
    case OptLevel::O0: cg_opt = llvm::CodeGenOptLevel::None; break;
    case OptLevel::O1: cg_opt = llvm::CodeGenOptLevel::Less; break;
    case OptLevel::O2: cg_opt = llvm::CodeGenOptLevel::Default; break;
    case OptLevel::O3: cg_opt = llvm::CodeGenOptLevel::Aggressive; break;
    }

    std::unique_ptr<llvm::TargetMachine> tm(target->createTargetMachine(
        triple, "generic", "", opts, llvm::Reloc::PIC_, std::nullopt, cg_opt));
    if (tm == nullptr)
        return std::unexpected(std::string("failed to create LLVM TargetMachine"));

    module.setDataLayout(tm->createDataLayout());

    std::error_code ec;
    llvm::raw_fd_ostream dest(obj_path.string(), ec, llvm::sys::fs::OF_None);
    if (ec) {
        return std::unexpected(support::format(
            "failed to open object file '{}': {}", obj_path.string(),
            ec.message()));
    }

    llvm::legacy::PassManager pm;
    if (tm->addPassesToEmitFile(pm, dest, nullptr,
                                llvm::CodeGenFileType::ObjectFile)) {
        return std::unexpected(
            std::string("TargetMachine cannot emit native object files"));
    }

    pm.run(module);
    dest.flush();
    return {};
}

std::expected<void, std::string>
link_native_executable(std::span<const std::filesystem::path> object_files,
                       std::span<const std::filesystem::path> runtime_libs,
                       const std::filesystem::path& output_exe,
                       support::Logger* logger, Sanitizer sanitizer)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "link_native_executable");
    std::vector<std::string> args{native_linker_driver()};
    for (const auto& obj : object_files)
        args.push_back(obj.string());
    for (const auto& lib : runtime_libs)
        args.push_back(lib.string());
    args.insert(args.end(), {"-o", output_exe.string()});
    switch (sanitizer) {
    case Sanitizer::Address: args.emplace_back("-fsanitize=address"); break;
    case Sanitizer::Thread: args.emplace_back("-fsanitize=thread"); break;
    case Sanitizer::None:
        // The runtime calls into the sanitizers when it was built with them.
        if (const std::string flags = SLANG_RUNTIME_LINK_FLAGS; !flags.empty())
            args.push_back(flags);
        break;
    }
    args.insert(args.end(), {"-pthread", "-lm", "-ldl"});
    if (const std::string linker = fast_linker_flag(); !linker.empty())
        args.push_back(linker);

    if (logger != nullptr) {
        std::string trace;
        for (const std::string& arg : args)
            trace += arg + ' ';
        logger->debug(support::LogCategory::Codegen, trace);
    }
    return run_program(std::move(args));
}

} // namespace slang::codegen
