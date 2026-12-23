/// @file
/// @brief Native object (`.o`) emission via LLVM `TargetMachine` and AOT executable linking.

#ifndef SLANG_CODEGEN_OBJECT_EMITTER_HPP
#define SLANG_CODEGEN_OBJECT_EMITTER_HPP

#include "slang/codegen/pass_pipeline.hpp"

#include <expected>
#include <filesystem>
#include <span>
#include <string>

// Documented where they are defined.
/// @cond
namespace slang::support {
class Logger;
} // namespace slang::support

namespace llvm {
class Module;
} // namespace llvm

/// @endcond

namespace slang::codegen {

/// @brief Emits a relocatable native object file (`.o`) for @p module using the host LLVM
/// TargetMachine.
/// @param module Verified LLVM module (its data layout and target triple are configured for host).
/// @param obj_path Destination `.o` path.
/// @param opt_level Optimization level applied to TargetMachine code generation.
/// @param logger Optional logger for phase timings.
/// @param stack_usage Where LLVM writes the size of each stack frame; empty for nowhere.
/// @return Empty expected on success, or an error description.
[[nodiscard]] std::expected<void, std::string>
emit_object_file(llvm::Module& module, const std::filesystem::path& obj_path,
                 OptLevel opt_level = OptLevel::O0, support::Logger* logger = nullptr,
                 const std::filesystem::path& stack_usage = {});

/// @brief Makes an object link only with the runtime that fits the options it was made with.
///
/// For objects that something else than `slangc` links. ThreadSanitizer sees nothing of the plain
/// runtime, so a program made with `--race` would get reports about code that is right. The other
/// way round, races would go unnoticed. Instead the linker now says that `slang_rt_built_with_race`
/// is missing, or another name of this kind.
/// @param module Module that is about to be emitted.
/// @param sanitizer Sanitizer that it was built with.
void require_fitting_runtime(llvm::Module& module, Sanitizer sanitizer);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_OBJECT_EMITTER_HPP
