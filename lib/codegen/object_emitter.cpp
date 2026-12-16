/// @file
/// @brief Native `.o` object emission via LLVM 21 TargetMachine and AOT executable linking.

#include "slang/codegen/object_emitter.hpp"

#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"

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

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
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

/// @brief Runs a program without a shell, so any character in a path is safe.
/// @param args Program, searched in `PATH`, and its arguments.
/// @return Empty expected when it exits with status 0, or what went wrong.
std::expected<void, std::string> run_program(std::vector<std::string>& args)
{
    std::vector<char*> argv;
    for (std::string& arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);

    pid_t pid = 0;
    const int rc =
        ::posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ);
    if (rc != 0) {
        return std::unexpected(
            support::format("cannot run '{}': {}", args[0], std::strerror(rc)));
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return std::unexpected(support::format("cannot wait for '{}': {}",
                                               args[0], std::strerror(errno)));
        }
    }
    if (WIFSIGNALED(status)) {
        return std::unexpected(support::format("'{}' was stopped by signal {}",
                                           args[0], WTERMSIG(status)));
    }
    if (WEXITSTATUS(status) != 0) {
        return std::unexpected(support::format("'{}' failed with exit code {}",
                                           args[0], WEXITSTATUS(status)));
    }
    return {};
}

} // namespace

std::expected<void, std::string>
emit_object_file(llvm::Module& module, const std::filesystem::path& obj_path,
                 OptLevel opt_level, support::Logger* logger)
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
                       support::Logger* logger)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "link_native_executable");
    std::vector<std::string> args{native_linker_driver()};
    for (const auto& obj : object_files)
        args.push_back(obj.string());
    for (const auto& lib : runtime_libs)
        args.push_back(lib.string());
    args.insert(args.end(), {"-o", output_exe.string()});
    // The runtime calls into the sanitizers when it was built with them.
    if (const std::string flags = SLANG_RUNTIME_LINK_FLAGS; !flags.empty())
        args.push_back(flags);
    args.insert(args.end(), {"-pthread", "-lm", "-ldl"});

    if (logger != nullptr) {
        std::string trace;
        for (const std::string& arg : args)
            trace += arg + ' ';
        logger->debug(support::LogCategory::Codegen, trace);
    }
    return run_program(args);
}

} // namespace slang::codegen
