/// @file
/// @brief Entry points of lowering typed HIR to LLVM IR (`emit_llvm_ir`).

#include "slang/codegen/ir_emitter.hpp"

#include "slang/support/logger.hpp"

#include "ir_emitter_impl.hpp"

#include <expected>
#include <memory>
#include <string>

namespace slang::codegen {

std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod,
             const EmitOptions& opts, support::Logger* logger)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "emit_llvm_ir");
    auto llvm_mod = backend.create_module(hir_mod.name);
    IrEmitter emitter(backend.context(), *llvm_mod, hir_mod, opts);
    if (auto res = emitter.emit(); !res)
        return std::unexpected(res.error());
    if (auto verified = backend.verify_module(*llvm_mod); !verified)
        return std::unexpected(verified.error());
    return llvm_mod;
}

std::expected<std::unique_ptr<llvm::Module>, std::string>
emit_llvm_ir(LlvmBackendContext& backend, const hir::HirModule& hir_mod,
             support::Logger* logger, bool emit_entry_shim)
{
    EmitOptions opts;
    opts.emit_entry_shim = emit_entry_shim;
    return emit_llvm_ir(backend, hir_mod, opts, logger);
}

} // namespace slang::codegen
