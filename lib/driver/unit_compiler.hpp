/// @file
/// @brief Compiles one module of a program to an object or to ThinLTO bitcode,
///        and runs such work on all cores.

#ifndef SLANG_DRIVER_UNIT_COMPILER_HPP
#define SLANG_DRIVER_UNIT_COMPILER_HPP

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>

#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/pass_pipeline.hpp"
#include "slang/hir/hir.hpp"
#include "slang/support/logger.hpp"

namespace slang::driver {

/// @brief How to compile a unit.
struct UnitTarget {
    codegen::OptLevel level = codegen::OptLevel::O0; ///< Optimisation level.
    codegen::Sanitizer sanitizer = codegen::Sanitizer::None; ///< Checks to add.
    bool thin = false; ///< Write bitcode for ThinLTO instead of machine code.
};

/// @brief Compiles the unit that @p opts names and writes it to @p object.
/// @param hir Checked program; only read, so threads may share it.
/// @param opts Which unit, and how to emit it.
/// @param object Where to write it.
/// @param target Level, sanitizer, and whether to write bitcode.
/// @param logger Logger of this thread, or null; loggers are not shared.
/// @return Empty on success, otherwise what went wrong.
[[nodiscard]] std::string compile_unit(const hir::HirModule& hir,
                                       const codegen::EmitOptions& opts,
                                       const std::filesystem::path& object,
                                       const UnitTarget& target,
                                       support::Logger* logger);

/// @brief Lets LLVM set up its signal handling on the calling thread, which
///        must be the main one, before any other thread uses LLVM.
void prepare_threads();

/// @brief Calls @p work for 0 to @p count - 1, on as many threads as there
///        are cores, and returns when all calls have.
/// @param count Number of calls.
/// @param work What to do with each number; must touch nothing shared.
void parallel_for(std::size_t count, const std::function<void(std::size_t)>& work);

} // namespace slang::driver

#endif // SLANG_DRIVER_UNIT_COMPILER_HPP
