/// @file
/// @brief Typed HIR to LLVM 21 IR emitter supporting arbitrary iN, f-strings,
///        bigint, Regions, Drop elaboration, and dual-entry coroutines.

#ifndef SLANG_CODEGEN_IR_EMITTER_HPP
#define SLANG_CODEGEN_IR_EMITTER_HPP

#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "slang/codegen/llvm_context.hpp"
#include "slang/hir/hir.hpp"

namespace slang::support {
class Logger;
} // namespace slang::support

namespace slang::codegen {

/// @brief Symbol of `i64()`, which runs `main` and returns the exit status.
///
/// An `Err` returned by `main` is printed to stderr and gives status 1.
inline constexpr const char* kRunEntry = "__slang_run";

/// @brief Options controlling LLVM IR emission, debug metadata, and instrumentation.
struct EmitOptions {
    bool emit_entry_shim = false;      ///< Wrap user `main` in C-ABI `int main(int argc, char** argv)`.
    bool emit_run_entry = false;       ///< Emit kRunEntry, which the JIT calls to run the program.
    bool emit_debug_info = false;      ///< Emit DWARF v5 debug info (`-g`) via `llvm::DIBuilder`.
    bool frame_pointers = false;       ///< Preserve frame pointers (`"frame-pointer"="all"`).
    bool profile_alloc = false;        ///< Enable allocation counters (`--profile=alloc`).
    bool profile_region = false;       ///< Enable region telemetry (`--profile=region`).
    bool profile_coro = false;         ///< Enable coroutine telemetry (`--profile=coro`).
    bool instrument_functions = false; ///< Emit function entry/exit trace hooks.
    std::string source_filename = {};  ///< Primary source file path for DWARF metadata.
    std::vector<std::string> imported_filenames = {}; ///< Paths of the files with `SourceLocation::file` 1, 2, ...
};

/// @brief Lowers a verified Typed hir::HirModule into an `llvm::Module` bound to @p backend.
/// @param backend Owning LLVM 21 backend context.
/// @param hir_mod Typed HIR module produced by slang::sema::SemanticAnalyzer.
/// @param opts Emission options controlling entry shim, DWARF, frame pointers, and telemetry.
/// @param logger Optional logger for codegen phase timings and diagnostics.
/// @return Verified owning `llvm::Module` on success, or an error string on lowering/verification failure.
[[nodiscard]] std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod,
             const EmitOptions& opts, support::Logger* logger = nullptr);

/// @brief Lowers a verified Typed hir::HirModule into an `llvm::Module` bound to @p backend.
/// @param backend Owning LLVM 21 backend context.
/// @param hir_mod Typed HIR module produced by slang::sema::SemanticAnalyzer.
/// @param logger Optional logger for codegen phase timings and diagnostics.
/// @param emit_entry_shim When `true`, wraps user `main` in a C-ABI `int main(int argc, char** argv)` startup shim.
/// @return Verified owning `llvm::Module` on success, or an error string on lowering/verification failure.
[[nodiscard]] std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod,
             support::Logger* logger = nullptr, bool emit_entry_shim = false);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_IR_EMITTER_HPP
