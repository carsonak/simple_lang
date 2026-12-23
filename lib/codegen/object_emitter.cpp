/// @file
/// @brief Native `.o` object emission via LLVM 21 TargetMachine and AOT executable linking.

#include "slang/codegen/object_emitter.hpp"

#include "target_machine.hpp"

#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"
#include "slang/support/process.hpp"

#include <llvm/IR/GlobalVariable.h>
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
#include <llvm/Transforms/Utils/ModuleUtils.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace slang::codegen {

namespace {

/// @brief Names the compiler that links executables.
/// @return The one that built the runtime, because sanitizer libraries differ between compilers;
///         `c++` when it is not on this machine.
std::string native_linker_driver() {
  const std::string built_with = SLANG_HOST_CXX;
  return ::access(built_with.c_str(), X_OK) == 0 ? built_with : "c++";
}

/// @brief Chooses the fastest linker that is installed.
/// @return `-fuse-ld=mold` or `-fuse-ld=lld` when `ld.mold` or `ld.lld` is in `PATH`, else empty
///         for the compiler's own. mold links a small program in about half the time of `ld.bfd`,
///         which is most of an unoptimised build.
std::string fast_linker_flag() {
  static const std::string kChosen = [] {
    const char* path = std::getenv("PATH");
    if (path == nullptr)
      return std::string();
    for (const std::string_view linker : {"mold", "lld"}) {
      std::string_view dirs = path;
      while (!dirs.empty()) {
        const auto end = std::min(dirs.find(':'), dirs.size());
        const std::filesystem::path candidate =
            std::filesystem::path(dirs.substr(0, end)) / ("ld." + std::string(linker));
        if (::access(candidate.c_str(), X_OK) == 0)
          return "-fuse-ld=" + std::string(linker);
        dirs.remove_prefix(std::min(dirs.size(), end + 1));
      }
    }
    return std::string();
  }();
  return kChosen;
}

/// @brief Runs a program that should print nothing and succeed.
/// @param args Program, searched in `PATH`, and its arguments.
/// @return Empty expected when it exits with status 0, or what went wrong.
std::expected<void, std::string> run_program(std::vector<std::string> args) {
  const std::string name = args.front();
  const auto result = support::run_process(support::ProcessRequest{.args = std::move(args)});
  if (!result)
    return std::unexpected(result.error());
  if (!result->succeeded()) {
    return std::unexpected(support::format("'{}' failed: {}\n{}", name, result->describe(),
                                           result->out + result->err));
  }
  return {};
}

} // namespace

std::expected<void, std::string> emit_object_file(llvm::Module& module,
                                                  const std::filesystem::path& obj_path,
                                                  OptLevel opt_level, support::Logger* logger,
                                                  const std::filesystem::path& stack_usage) {
  support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen, "emit_object_file");
  llvm::TargetOptions opts;
  opts.StackUsageOutput = stack_usage.string();
  auto made = make_target_machine(opt_level, opts);
  if (!made)
    return std::unexpected(made.error());
  const std::unique_ptr<llvm::TargetMachine> tm = std::move(*made);
  module.setTargetTriple(tm->getTargetTriple());
  module.setDataLayout(tm->createDataLayout());

  std::error_code ec;
  llvm::raw_fd_ostream dest(obj_path.string(), ec, llvm::sys::fs::OF_None);
  if (ec) {
    return std::unexpected(
        support::format("failed to open object file '{}': {}", obj_path.string(), ec.message()));
  }

  llvm::legacy::PassManager pm;
  if (tm->addPassesToEmitFile(pm, dest, nullptr, llvm::CodeGenFileType::ObjectFile)) {
    return std::unexpected(std::string("TargetMachine cannot emit native object files"));
  }

  pm.run(module);
  dest.flush();
  return {};
}

std::expected<void, std::string>
link_native_executable(std::span<const std::filesystem::path> object_files,
                       std::span<const std::filesystem::path> runtime_libs,
                       const std::filesystem::path& output_exe, support::Logger* logger,
                       Sanitizer sanitizer, bool strip) {
  support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen, "link_native_executable");
  std::vector<std::string> args{native_linker_driver()};
  for (const auto& obj : object_files)
    args.push_back(obj.string());
  for (const auto& lib : runtime_libs)
    args.push_back(lib.string());
  args.insert(args.end(), {"-o", output_exe.string()});
  switch (sanitizer) {
  case Sanitizer::Address:
    args.emplace_back("-fsanitize=address");
    break;
  case Sanitizer::Thread:
    args.emplace_back("-fsanitize=thread");
    break;
  case Sanitizer::None:
    // The runtime calls into the sanitizers when it was built with them.
    if (const std::string flags = SLANG_RUNTIME_LINK_FLAGS; !flags.empty())
      args.push_back(flags);
    break;
  }
  args.insert(args.end(), {"-pthread", "-lm", "-ldl", "-Wl,--gc-sections"});
  if (strip)
    args.emplace_back("-s");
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

void require_fitting_runtime(llvm::Module& module, Sanitizer sanitizer) {
  const char* name = "slang_rt_built_without_sanitizer";
  if (sanitizer == Sanitizer::Address)
    name = "slang_rt_built_with_asan";
  else if (sanitizer == Sanitizer::Thread)
    name = "slang_rt_built_with_race";
  llvm::Constant* const mark =
      module.getOrInsertGlobal(name, llvm::Type::getInt8Ty(module.getContext()));
  auto* const use =
      new llvm::GlobalVariable(module, mark->getType(), /*isConstant=*/true,
                               llvm::GlobalValue::PrivateLinkage, mark, "slang.fitting_runtime");
  llvm::appendToUsed(module, {use}); // or the linker drops it with the question it asks
}

} // namespace slang::codegen
