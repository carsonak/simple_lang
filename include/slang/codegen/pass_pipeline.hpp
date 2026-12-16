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

/// @brief Runs the LLVM 21 optimization and coroutine lowering pipeline on @p module in place.
/// @param module LLVM module to optimize.
/// @param level Requested optimization level (`O0..O3`).
/// @param logger Optional logger for phase timings.
/// @return Empty expected on success, or a verifier/pipeline error description.
[[nodiscard]] std::expected<void, std::string>
run_optimization_pipeline(llvm::Module& module, OptLevel level,
                          support::Logger* logger = nullptr);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_PASS_PIPELINE_HPP
