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
#include <llvm/Support/raw_ostream.h>
#include <llvm/Transforms/Coroutines/CoroCleanup.h>
#include <llvm/Transforms/Coroutines/CoroEarly.h>
#include <llvm/Transforms/Coroutines/CoroElide.h>
#include <llvm/Transforms/Coroutines/CoroSplit.h>

namespace slang::codegen {

std::expected<void, std::string>
run_optimization_pipeline(llvm::Module& module, OptLevel level,
                          support::Logger* logger)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "pass_pipeline");

    llvm::LoopAnalysisManager lam;
    llvm::FunctionAnalysisManager fam;
    llvm::CGSCCAnalysisManager cgam;
    llvm::ModuleAnalysisManager mam;

    llvm::PassBuilder pb;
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
