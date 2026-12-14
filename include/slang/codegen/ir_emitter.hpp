/// @file
/// @brief Typed HIR to LLVM 21 IR emitter supporting arbitrary iN, f-strings,
///        bigint, Regions, Drop elaboration, and dual-entry coroutines.

#ifndef SLANG_CODEGEN_IR_EMITTER_HPP
#define SLANG_CODEGEN_IR_EMITTER_HPP

#include <expected>
#include <memory>
#include <string>

#include "slang/codegen/llvm_context.hpp"
#include "slang/hir/hir.hpp"
#include "slang/support/logger.hpp"

namespace slang::codegen {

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
