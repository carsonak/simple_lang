/// @file
/// @brief Implementation of LLVM 21 PassBuilder optimization and coroutine lowering pipeline.

#include "slang/codegen/pass_pipeline.hpp"

#include "slang/support/logger.hpp"

#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/PassManager.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/StandardInstrumentations.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Transforms/Coroutines/CoroCleanup.h>
#include <llvm/Transforms/Coroutines/CoroEarly.h>
#include <llvm/Transforms/Coroutines/CoroElide.h>
#include <llvm/Transforms/Coroutines/CoroSplit.h>
#include <llvm/Transforms/Instrumentation/AddressSanitizer.h>
#include <llvm/Transforms/Instrumentation/ThreadSanitizer.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>

#include <optional>

namespace slang::codegen {

namespace {

/// @brief Marks the functions that a sanitizer has to check.
/// @param module Module before coroutines are split, so the parts inherit it.
/// @param sanitizer The sanitizer, not `None`.
void mark_functions(llvm::Module& module, Sanitizer sanitizer)
{
    for (auto& fn : module) {
        if (fn.isDeclaration())
            continue;
        fn.addFnAttr(sanitizer == Sanitizer::Address
                         ? llvm::Attribute::SanitizeAddress
                         : llvm::Attribute::SanitizeThread);
    }
}

/// @brief Makes functions touch every page of a large frame in order, so that
///        none jumps over the guard pages below the stack.
/// @param module Module before coroutines are split, so the parts inherit it.
void probe_stack(llvm::Module& module)
{
    for (auto& fn : module) {
        if (!fn.isDeclaration())
            fn.addFnAttr("probe-stack", "inline-asm");
    }
}

/// @brief Adds the passes that insert the checks of a sanitizer.
/// @param passes Pipeline, complete up to here.
/// @param sanitizer The sanitizer, not `None`.
void add_sanitizer_passes(llvm::ModulePassManager& passes, Sanitizer sanitizer)
{
    if (sanitizer == Sanitizer::Address) {
        passes.addPass(
            llvm::AddressSanitizerPass(llvm::AddressSanitizerOptions{}));
        return;
    }
    passes.addPass(llvm::ModuleThreadSanitizerPass());
    passes.addPass(llvm::createModuleToFunctionPassAdaptor(
        llvm::ThreadSanitizerPass()));
}

} // namespace

std::expected<void, std::string>
run_optimization_pipeline(llvm::Module& module, OptLevel level,
                          support::Logger* logger, Sanitizer sanitizer)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "pass_pipeline");

    probe_stack(module);
    if (sanitizer != Sanitizer::None) {
        // Where the shadow memory lies depends on the target.
        module.setTargetTriple(
            llvm::Triple(llvm::sys::getDefaultTargetTriple()));
        mark_functions(module, sanitizer);
    }

    llvm::LoopAnalysisManager lam;
    llvm::FunctionAnalysisManager fam;
    llvm::CGSCCAnalysisManager cgam;
    llvm::ModuleAnalysisManager mam;

    llvm::PassInstrumentationCallbacks callbacks;
    llvm::StandardInstrumentations instrumentations(
        module.getContext(), false, SLANG_VERIFY_EACH_PASS);
    if (SLANG_VERIFY_EACH_PASS)
        instrumentations.registerCallbacks(callbacks, &mam);
    llvm::PassBuilder pb(nullptr, llvm::PipelineTuningOptions(), std::nullopt,
                         &callbacks);
    pb.registerModuleAnalyses(mam);
    pb.registerCGSCCAnalyses(cgam);
    pb.registerFunctionAnalyses(fam);
    pb.registerLoopAnalyses(lam);
    pb.crossRegisterProxies(lam, fam, cgam, mam);

    // Lower any llvm.coro.* stackless coroutine entries before general optimization.
    bool has_coro = false;
    for (const auto& fn : module) {
        if (fn.isDeclaration() && fn.getName().starts_with("llvm.coro.")) {
            has_coro = true;
            break;
        }
    }
    if (has_coro) {
        llvm::ModulePassManager coro_pm;
        coro_pm.addPass(llvm::CoroEarlyPass());
        llvm::CGSCCPassManager cg_pm;
        cg_pm.addPass(llvm::CoroSplitPass());
        coro_pm.addPass(
            llvm::createModuleToPostOrderCGSCCPassAdaptor(std::move(cg_pm)));
        llvm::FunctionPassManager fn_pm;
        fn_pm.addPass(llvm::CoroElidePass());
        coro_pm.addPass(llvm::createModuleToFunctionPassAdaptor(std::move(fn_pm)));
        coro_pm.addPass(llvm::CoroCleanupPass());
        coro_pm.run(module, mam);
    }

    llvm::OptimizationLevel opt = llvm::OptimizationLevel::O0;
    switch (level) {
    case OptLevel::O0: opt = llvm::OptimizationLevel::O0; break;
    case OptLevel::O1: opt = llvm::OptimizationLevel::O1; break;
    case OptLevel::O2: opt = llvm::OptimizationLevel::O2; break;
    case OptLevel::O3: opt = llvm::OptimizationLevel::O3; break;
    }

    llvm::ModulePassManager mpm = pb.buildPerModuleDefaultPipeline(opt);
    if (sanitizer != Sanitizer::None)
        add_sanitizer_passes(mpm, sanitizer);
    mpm.run(module, mam);

    std::string err_buf;
    llvm::raw_string_ostream err_os(err_buf);
    if (llvm::verifyModule(module, &err_os)) {
        err_os.flush();
        return std::unexpected(err_buf);
    }
    return {};
}

} // namespace slang::codegen
