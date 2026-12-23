/// @file
/// @brief Optimised builds from modules compiled on their own: ThinLTO.
///
/// Each module is optimised alone and kept as bitcode with a summary. When the program is linked,
/// LLVM reads the summaries, copies the functions worth inlining from one module into another,
/// optimises each module again, and makes its machine code, all modules at the same time.

#ifndef SLANG_CODEGEN_THIN_LTO_HPP
#define SLANG_CODEGEN_THIN_LTO_HPP

#include "slang/codegen/pass_pipeline.hpp"
#include "slang/support/logger.hpp"

#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

// Documented where they are defined.
/// @cond
namespace llvm {
class Module;
} // namespace llvm

/// @endcond

namespace slang::codegen {

/// @brief Writes a module, optimised by run_optimization_pipeline() with `thin_prelink`, as bitcode
///        with the summary that ThinLTO reads.
/// @param module The module.
/// @param path Where the bitcode goes.
/// @return Empty expected, or what went wrong.
[[nodiscard]] std::expected<void, std::string>
write_thin_bitcode(llvm::Module& module, const std::filesystem::path& path);

/// @brief Optimises bitcode files together and makes their machine code.
/// @param bitcode Files from write_thin_bitcode(), the program's own first.
/// @param directory Where the objects go.
/// @param level Optimisation level.
/// @param cache Where LLVM keeps what it made, to use again when a module and what it takes from
///        others stay the same; empty for no cache.
/// @param logger Optional logger for phase timings.
/// @return The objects, or what went wrong.
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, std::string>
thin_link(std::span<const std::filesystem::path> bitcode, const std::filesystem::path& directory,
          OptLevel level, const std::filesystem::path& cache, support::Logger* logger = nullptr);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_THIN_LTO_HPP
