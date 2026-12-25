/// @file
/// @brief Typed HIR to LLVM 21 IR emitter supporting arbitrary iN, f-strings, bigint, Regions, Drop
///        elaboration, and dual-entry coroutines.

#ifndef SLANG_CODEGEN_IR_EMITTER_HPP
#define SLANG_CODEGEN_IR_EMITTER_HPP

#include "slang/codegen/llvm_context.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/source/source_buffer.hpp"

#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <vector>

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
  bool emit_entry_shim = false; ///< Wrap user `main` in C-ABI `int main(int argc, char** argv)`.
  bool emit_run_entry = false;  ///< Emit kRunEntry, which the JIT calls to run the program.
  std::vector<std::string> tests = {}; ///< Functions that kRunEntry can call: the program's first
                                       ///< argument is the index of one. Empty for `main`.
  bool emit_debug_info = false;        ///< Emit DWARF v5 debug info (`-g`) via `llvm::DIBuilder`.
  bool emit_line_tables = false; ///< Emit only DWARF line tables, for traces (`--trace=lines`).
  bool unwind_tables = true;     ///< Describe the stack frame of every function, which traces,
                                 ///< debuggers and profilers need to find its caller.
  bool frame_pointers = false;   ///< Preserve frame pointers (`"frame-pointer"="all"`).
  bool overflow_checks =
      false; ///< Stop the program when an operator's result does not fit its integer type.
  bool profile_alloc = false;        ///< Enable allocation counters (`--count=alloc`).
  bool profile_region = false;       ///< Enable region telemetry (`--count=region`).
  bool profile_coro = false;         ///< Enable coroutine telemetry (`--count=coro`).
  bool instrument_functions = false; ///< Emit function entry/exit trace hooks.
  /// Files of the program, the one with `SourceLocation::file` 0 first. Debug info and the messages
  /// of traps name them, and a failed `assert` quotes them. May be empty; they must live as long as
  /// the emission.
  std::vector<const source::SourceBuffer*> sources = {};
  /// When set, only the code of this module (`std.core`; empty for the program's own) is emitted,
  /// and the functions of other modules are only declared. Instances of generic functions and
  /// closures, which any module can need, are emitted where they are used, as `linkonce_odr`. A
  /// library module gets all its functions, so that its object serves every program.
  std::optional<std::string> unit = {};
};

/// @brief Tells whether a program starts, waits for or stops coroutines.
///
/// Only then do functions get coroutine copies, so the object of a library module depends on it.
/// @param hir The whole program.
/// @return `true` when a function in it uses `cor`, `wait`, `yield;` or `select`.
[[nodiscard]] bool uses_coroutines(const hir::HirModule& hir);

/// @brief Lowers a verified Typed hir::HirModule into an `llvm::Module` bound to @p backend.
/// @param backend Owning LLVM 21 backend context.
/// @param hir_mod Typed HIR module produced by slang::sema::SemanticAnalyzer.
/// @param opts Emission options controlling entry shim, DWARF, frame pointers, and telemetry.
/// @param logger Optional logger for codegen phase timings and diagnostics.
/// @return Verified owning `llvm::Module` on success, or an error string on lowering/verification
/// failure.
[[nodiscard]] std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod, const EmitOptions& opts,
             support::Logger* logger = nullptr);

/// @brief Lowers a verified Typed hir::HirModule into an `llvm::Module` bound to @p backend.
/// @param backend Owning LLVM 21 backend context.
/// @param hir_mod Typed HIR module produced by slang::sema::SemanticAnalyzer.
/// @param logger Optional logger for codegen phase timings and diagnostics.
/// @param emit_entry_shim When `true`, wraps user `main` in a C-ABI `int main(int argc, char**
/// argv)` startup shim.
/// @return Verified owning `llvm::Module` on success, or an error string on lowering/verification
/// failure.
[[nodiscard]] std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod,
             support::Logger* logger = nullptr, bool emit_entry_shim = false);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_IR_EMITTER_HPP
