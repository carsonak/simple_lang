/// @file
/// @brief Implementation of linking.

#include "slang/codegen/linker.hpp"

#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"
#include "slang/support/process.hpp"

#include <llvm/Config/llvm-config.h>

#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <unistd.h>
#include <utility>

namespace slang::codegen {

namespace {

/// @brief Tells whether a program can be started by its name alone.
/// @param name File name of the program.
/// @return Whether a directory of `PATH` has it.
bool is_in_path(std::string_view name) {
  const char* const path = std::getenv("PATH");
  std::string_view dirs = path == nullptr ? "" : path;
  while (!dirs.empty()) {
    const auto end = std::min(dirs.find(':'), dirs.size());
    const std::filesystem::path candidate = std::filesystem::path(dirs.substr(0, end)) / name;
    if (::access(candidate.c_str(), X_OK) == 0)
      return true;
    dirs.remove_prefix(std::min(dirs.size(), end + 1));
  }
  return false;
}

/// @brief Names the compiler that links for this machine.
/// @return The one that built the runtime, because sanitizer libraries differ between compilers;
///         `c++` when it is not on this machine.
std::string native_linker() {
  const std::string built_with = SLANG_HOST_CXX;
  return ::access(built_with.c_str(), X_OK) == 0 ? built_with : "c++";
}

/// @brief Finds a compiler that links for any system.
/// @return `clang++`, or the name that Linux distributions give the version we use; empty when
///         neither is installed.
std::string cross_linker() {
  for (const std::string& name :
       {std::string("clang++"), "clang++-" + std::to_string(LLVM_VERSION_MAJOR)}) {
    if (is_in_path(name))
      return name;
  }
  return {};
}

/// @brief Tells whether a compiler makes code for any system and has to be told which.
/// @param linker Name or path of the compiler.
/// @return Whether it is Clang.
bool takes_target(const std::string& linker) {
  return std::filesystem::path(linker).filename().string().starts_with("clang");
}

/// @brief Chooses the fastest linker that is installed.
/// @return `-fuse-ld=mold` or `-fuse-ld=lld` when `ld.mold` or `ld.lld` is in `PATH`, else empty
///         for the compiler's own. mold links a small program in about half the time of `ld.bfd`,
///         which is most of an unoptimised build. Both link for other systems as well.
const std::string& fast_linker_flag() {
  static const std::string kChosen = [] {
    for (const std::string linker : {"mold", "lld"}) {
      if (is_in_path("ld." + linker))
        return "-fuse-ld=" + linker;
    }
    return std::string();
  }();
  return kChosen;
}

/// @brief The option that links the library of a sanitizer.
/// @param request What to link.
/// @return The option, or empty. A checked build of the compiler has a runtime for this machine
/// that
///         calls into sanitizers itself.
std::string sanitizer_flag(const LinkRequest& request) {
  switch (request.sanitizer) {
  case Sanitizer::Address:
    return "-fsanitize=address";
  case Sanitizer::Thread:
    return "-fsanitize=thread";
  case Sanitizer::None:
    break;
  }
  // Empty unless the runtime of this build has sanitizers itself.
  constexpr std::string_view kFlagsOfThisBuild = SLANG_RUNTIME_LINK_FLAGS;
  return request.target.empty() ? std::string(kFlagsOfThisBuild) : std::string();
}

} // namespace

std::expected<std::vector<std::string>, std::string> linker_command(const LinkRequest& request) {
  std::string linker = request.linker;
  if (linker.empty())
    linker = request.target.empty() ? native_linker() : cross_linker();
  if (linker.empty())
    return std::unexpected(support::format(
        "linking a program for {} needs clang++, which is not installed; or name a compiler for "
        "that system with --linker",
        request.target));

  std::vector<std::string> args{linker};
  if (!request.target.empty() && takes_target(linker))
    args.push_back("--target=" + request.target);
  for (const auto& object : request.objects)
    args.push_back(object.string());
  for (const auto& archive : request.runtime)
    args.push_back(archive.string());
  args.insert(args.end(), {"-o", request.output.string()});
  if (std::string flag = sanitizer_flag(request); !flag.empty())
    args.push_back(std::move(flag));
  args.insert(args.end(), {"-pthread", "-lm", "-ldl", "-Wl,--gc-sections"});
  if (request.strip)
    args.emplace_back("-s");
  if (const std::string& flag = fast_linker_flag(); !flag.empty())
    args.push_back(flag);
  return args;
}

std::expected<void, std::string> link_executable(const LinkRequest& request,
                                                 support::Logger* logger) {
  const support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen, "link_executable");
  auto args = linker_command(request);
  if (!args)
    return std::unexpected(std::move(args.error()));
  if (logger != nullptr) {
    std::string trace;
    for (const std::string& arg : *args)
      trace += arg + ' ';
    logger->debug(support::LogCategory::Codegen, trace);
  }

  const std::string name = args->front();
  const auto result = support::run_process(support::ProcessRequest{.args = *std::move(args)});
  if (!result)
    return std::unexpected(result.error());
  if (!result->succeeded())
    return std::unexpected(support::format("'{}' failed: {}\n{}", name, result->describe(),
                                           result->out + result->err));
  return {};
}

} // namespace slang::codegen
