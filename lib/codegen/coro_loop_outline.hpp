/// @file
/// @brief Outlines yield-free coroutine loop chunks into plain helpers with `noalias` parameters.
///
/// Inside a presplit coroutine, local structs (such as `Vec`) and pointer parameters move into the
/// heap frame when `CoroSplitPass` runs, losing `noalias` against writes through element pointers.
/// After `limit_loop()` isolates the yield-free inner stretch of a loop, extracting that stretch
/// into a plain internal function preserves `noalias` (and `readonly`) on its parameters through
/// `CoroSplitPass` and into ThinLTO, restoring pointer hoisting, unrolling, and vectorization.

#ifndef SLANG_LIB_CODEGEN_CORO_LOOP_OUTLINE_HPP
#define SLANG_LIB_CODEGEN_CORO_LOOP_OUTLINE_HPP

#include <string_view>

namespace llvm {
class Function;
class Module;
} // namespace llvm

namespace slang::codegen {

/// @brief Coroutine function attribute storing the bitmask of `noalias`-eligible argument indices.
inline constexpr std::string_view kCoroNoAliasParamsAttr = "slang-coro-noalias-params";

/// @brief Coroutine function attribute storing the bitmask of `readonly`-eligible argument indices.
inline constexpr std::string_view kCoroReadOnlyParamsAttr = "slang-coro-readonly-params";

/// @brief Metadata tag placed on entry-block allocas of non-cell coroutine locals before splitting.
inline constexpr std::string_view kCoroNoCellLocalMd = "slang.coro.local.nocell";

/// @brief Outlines yield-free memory-writing loops of presplit coroutine @p fn into plain helpers.
/// @param fn Presplit coroutine after `limit_loop()` has separated yield checks from hot chunks.
void outline_loop_chunks(llvm::Function& fn);

/// @brief Strips temporary coroutine alias-hint attributes and metadata from @p module.
/// @param module Module after `CoroSplitPass` has completed.
void strip_coro_alias_hints(llvm::Module& module);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CORO_LOOP_OUTLINE_HPP
