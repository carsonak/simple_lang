/// @file
/// @brief LLVM 21 new pass manager (`PassBuilder`) optimization and coroutine pipeline.

#ifndef SLANG_CODEGEN_PASS_PIPELINE_HPP
#define SLANG_CODEGEN_PASS_PIPELINE_HPP

#include <cstdint>
#include <expected>
#include <string>

/// @cond
namespace slang::support {
class Logger;
} // namespace slang::support

namespace llvm {
class Module;
} // namespace llvm
/// @endcond

namespace slang::codegen {

/// @brief Optimization level passed to LLVM 21 `PassBuilder`.
enum class OptLevel : std::uint8_t {
    O0 = 0, ///< Minimal lowering (`mem2reg` + coroutine split only).
    O1 = 1, ///< Fast optimization.
    O2 = 2, ///< Standard release optimization (`noalias`, SROA, vectorization).
    O3 = 3, ///< Aggressive release optimization.
};

/// @brief What a compiled program checks about its memory while it runs.
enum class Sanitizer : std::uint8_t {
    None,    ///< Nothing beyond what the language checks.
    Address, ///< Use of freed memory and accesses out of bounds (`--asan`).
    Thread,  ///< Data races (`--race`).
};

/// @brief Runs the LLVM 21 optimization and coroutine lowering pipeline on @p module in place.
/// @param module LLVM module to optimize.
/// @param level Requested optimization level (`O0..O3`).
/// @param logger Optional logger for phase timings.
/// @param sanitizer Checks to add after optimizing; the program has to be
///                  linked with the same one.
/// @param thin_prelink Runs the first half of ThinLTO instead, for a module
///        that is optimised again with the others when they are linked.
/// @return Empty expected on success, or a verifier/pipeline error description.
[[nodiscard]] std::expected<void, std::string>
run_optimization_pipeline(llvm::Module& module, OptLevel level,
                          support::Logger* logger = nullptr,
                          Sanitizer sanitizer = Sanitizer::None,
                          bool thin_prelink = false);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_PASS_PIPELINE_HPP
