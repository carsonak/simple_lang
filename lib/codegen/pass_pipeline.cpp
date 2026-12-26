/// @file
/// @brief Implementation of LLVM 21 PassBuilder optimization and coroutine lowering pipeline.

#include "slang/codegen/pass_pipeline.hpp"

#include "coro_loops.hpp"
#include "target_machine.hpp"

#include "slang/support/logger.hpp"

#include <llvm/ADT/STLExtras.h>
#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/PassManager.h>
#include <llvm/IR/Verifier.h>
#include <llvm/Passes/PassBuilder.h>
#include <llvm/Passes/StandardInstrumentations.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/TargetParser/Triple.h>
#include <llvm/Transforms/Coroutines/CoroCleanup.h>
#include <llvm/Transforms/Coroutines/CoroEarly.h>
#include <llvm/Transforms/Coroutines/CoroElide.h>
#include <llvm/Transforms/Coroutines/CoroSplit.h>
#include <llvm/Transforms/Instrumentation/AddressSanitizer.h>
#include <llvm/Transforms/Instrumentation/ThreadSanitizer.h>
#include <llvm/Transforms/Utils/LoopSimplify.h>
#include <llvm/Transforms/Utils/Mem2Reg.h>

#include <algorithm>
#include <optional>
#include <utility>

namespace slang::codegen {

namespace {

/// @brief Marks the functions that a sanitizer has to check.
/// @param module Module before coroutines are split, so the parts inherit it.
/// @param sanitizer The sanitizer, not `None`.
void mark_functions(llvm::Module& module, Sanitizer sanitizer) {
  for (auto& fn : module) {
    if (fn.isDeclaration())
      continue;
    fn.addFnAttr(sanitizer == Sanitizer::Address ? llvm::Attribute::SanitizeAddress
                                                 : llvm::Attribute::SanitizeThread);
  }
}

/// @brief Removes the reads and writes of values without a size, such as `()`.
///
/// They touch no memory, but AddressSanitizer reports one that lies outside, then crashes while it
/// prints an access of 0 bytes.
/// @param module Module that a sanitizer is going to check.
void drop_empty_accesses(llvm::Module& module) {
  const llvm::DataLayout& layout = module.getDataLayout();
  for (auto& fn : module) {
    for (llvm::Instruction& at : llvm::make_early_inc_range(llvm::instructions(fn))) {
      if ((!llvm::isa<llvm::LoadInst>(at) && !llvm::isa<llvm::StoreInst>(at)) ||
          !layout.getTypeStoreSize(llvm::getLoadStoreType(&at)).isZero())
        continue;
      if (llvm::isa<llvm::LoadInst>(at))
        at.replaceAllUsesWith(llvm::Constant::getNullValue(at.getType()));
      at.eraseFromParent();
    }
  }
}

/// @brief Makes functions touch every page of a large frame in order, so that none jumps over the
///        guard pages below the stack.
/// @param module Module before coroutines are split, so the parts inherit it.
void probe_stack(llvm::Module& module) {
  for (auto& fn : module) {
    if (!fn.isDeclaration())
      fn.addFnAttr("probe-stack", "inline-asm");
  }
}

/// @brief Adds the passes that insert the checks of a sanitizer.
/// @param passes Pipeline, complete up to here.
/// @param sanitizer The sanitizer, not `None`.
void add_sanitizer_passes(llvm::ModulePassManager& passes, Sanitizer sanitizer) {
  if (sanitizer == Sanitizer::Address) {
    passes.addPass(llvm::AddressSanitizerPass(llvm::AddressSanitizerOptions{}));
    return;
  }
  passes.addPass(llvm::ModuleThreadSanitizerPass());
  passes.addPass(llvm::createModuleToFunctionPassAdaptor(llvm::ThreadSanitizerPass()));
}

/// @brief Tells whether a module has coroutines to lower.
/// @param module Module to look at.
/// @return `true` when it declares an `llvm.coro.*` intrinsic.
bool has_coroutines(const llvm::Module& module) {
  return std::ranges::any_of(module, [](const llvm::Function& fn) {
    return fn.isDeclaration() && fn.getName().starts_with("llvm.coro.");
  });
}

/// @brief Lists the passes that turn coroutines into ordinary functions.
///
/// They run before the general optimizations, and at -O0 too.
/// @return The passes.
llvm::ModulePassManager coroutine_passes(OptLevel level) {
  llvm::ModulePassManager passes;
  llvm::FunctionPassManager before_loops;
  before_loops.addPass(llvm::PromotePass());
  before_loops.addPass(llvm::LoopSimplifyPass());
  passes.addPass(llvm::createModuleToFunctionPassAdaptor(std::move(before_loops)));
  passes.addPass(CoroLoopsPass(level != OptLevel::O0));
  passes.addPass(llvm::CoroEarlyPass());
  llvm::CGSCCPassManager split;
  split.addPass(llvm::CoroSplitPass());
  passes.addPass(llvm::createModuleToPostOrderCGSCCPassAdaptor(std::move(split)));
  passes.addPass(CoroLoopsCleanupPass());
  passes.addPass(llvm::createModuleToFunctionPassAdaptor(llvm::CoroElidePass()));
  passes.addPass(llvm::CoroCleanupPass());
  return passes;
}

} // namespace

std::expected<void, std::string> run_optimization_pipeline(llvm::Module& module, OptLevel level,
                                                           support::Logger* logger,
                                                           Sanitizer sanitizer, bool thin_prelink) {
  support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen, "pass_pipeline");

  probe_stack(module);
  if (sanitizer != Sanitizer::None) {
    // Where the shadow memory lies depends on the target.
    module.setTargetTriple(llvm::Triple(target_triple()));
    mark_functions(module, sanitizer);
    drop_empty_accesses(module);
  }

  llvm::LoopAnalysisManager lam;
  llvm::FunctionAnalysisManager fam;
  llvm::CGSCCAnalysisManager cgam;
  llvm::ModuleAnalysisManager mam;

  llvm::PassInstrumentationCallbacks callbacks;
  llvm::StandardInstrumentations instrumentations(module.getContext(), false,
                                                  SLANG_VERIFY_EACH_PASS);
  if (SLANG_VERIFY_EACH_PASS)
    instrumentations.registerCallbacks(callbacks, &mam);

  // LLVM's defaults leave both vectorizers off; Clang and the LTO backend turn them on from -O2,
  // and so must a build of the whole program, or it would be slower than one linked by ThinLTO.
  llvm::PipelineTuningOptions tuning;
  const bool vectorize = level == OptLevel::O2 || level == OptLevel::O3;
  tuning.LoopVectorization = vectorize;
  tuning.SLPVectorization = vectorize;

  // The target's costs and registers guide inlining, unrolling and vectorizing; the module gets its
  // layout so that they agree.
  auto made = make_target_machine(level);
  if (!made)
    return std::unexpected(made.error());
  const std::unique_ptr<llvm::TargetMachine> tm = std::move(*made);
  if (module.getTargetTriple().empty())
    module.setTargetTriple(tm->getTargetTriple());
  if (module.getDataLayout().isDefault())
    module.setDataLayout(tm->createDataLayout());
  llvm::PassBuilder pb(tm.get(), tuning, std::nullopt, &callbacks);
  pb.registerModuleAnalyses(mam);
  pb.registerCGSCCAnalyses(cgam);
  pb.registerFunctionAnalyses(fam);
  pb.registerLoopAnalyses(lam);
  pb.crossRegisterProxies(lam, fam, cgam, mam);

  if (has_coroutines(module))
    coroutine_passes(level).run(module, mam);

  llvm::OptimizationLevel opt = llvm::OptimizationLevel::O0;
  switch (level) {
  case OptLevel::O0:
    opt = llvm::OptimizationLevel::O0;
    break;
  case OptLevel::O1:
    opt = llvm::OptimizationLevel::O1;
    break;
  case OptLevel::O2:
    opt = llvm::OptimizationLevel::O2;
    break;
  case OptLevel::O3:
    opt = llvm::OptimizationLevel::O3;
    break;
  }

  llvm::ModulePassManager mpm = thin_prelink && level != OptLevel::O0
                                    ? pb.buildThinLTOPreLinkDefaultPipeline(opt)
                                    : pb.buildPerModuleDefaultPipeline(opt);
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
