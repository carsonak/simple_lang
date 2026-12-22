/// @file
/// @brief Implementation of LLVM 21 PassBuilder optimization and coroutine lowering pipeline.

#include "slang/codegen/pass_pipeline.hpp"

#include "target_machine.hpp"

#include "slang/support/logger.hpp"

#include <llvm/Analysis/CGSCCPassManager.h>
#include <llvm/Analysis/LoopAnalysisManager.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/Analysis/ScalarEvolution.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Dominators.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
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
#include <llvm/Transforms/Utils/BasicBlockUtils.h>
#include <llvm/Transforms/Utils/CodeExtractor.h>
#include <llvm/Transforms/Utils/LoopSimplify.h>
#include <llvm/Transforms/Utils/Mem2Reg.h>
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

/// @brief Maximum iterations per inner chunk of an outlined counted loop.
constexpr std::uint64_t kCoroLoopChunkStride = 1024;

/// @brief Coroutine frame metadata discovered from an unsplit `$coro` function.
struct CoroOutlineContext {
    llvm::Value* promise = nullptr;
    llvm::BasicBlock* free_bb = nullptr;
    llvm::BasicBlock* suspend_bb = nullptr;
};

/// @brief Locates the promise, `coro.free`, and `coro.suspend` blocks of @p fn.
std::optional<CoroOutlineContext> find_coro_context(llvm::Function& fn)
{
    CoroOutlineContext ctx;
    for (auto& bb : fn) {
        for (auto& inst : bb) {
            auto* call = llvm::dyn_cast<llvm::CallBase>(&inst);
            if (call == nullptr || call->getCalledFunction() == nullptr)
                continue;
            const llvm::StringRef name = call->getCalledFunction()->getName();
            if (name == "llvm.coro.id" && call->arg_size() >= 2)
                ctx.promise = call->getArgOperand(1);
            else if (name == "llvm.coro.free")
                ctx.free_bb = &bb;
            else if (name == "llvm.coro.end")
                ctx.suspend_bb = &bb;
        }
    }
    if (ctx.promise == nullptr || ctx.free_bb == nullptr ||
        ctx.suspend_bb == nullptr)
        return std::nullopt;
    return ctx;
}

/// @brief Returns true if any block in @p loop suspends or spawns/awaits.
bool loop_contains_suspend(const llvm::Loop* loop)
{
    for (const llvm::BasicBlock* bb : loop->getBlocks()) {
        for (const llvm::Instruction& inst : *bb) {
            const auto* call = llvm::dyn_cast<llvm::CallBase>(&inst);
            if (call == nullptr || call->getCalledFunction() == nullptr)
                continue;
            const llvm::StringRef name = call->getCalledFunction()->getName();
            if (name == "llvm.coro.suspend" ||
                name.starts_with("slang_rt_coro_prep_"))
                return true;
        }
    }
    return false;
}

/// @brief Extracts and clears any `"slang.coro_cancel"` block attached to @p header.
llvm::BasicBlock* take_cancel_block(llvm::BasicBlock* header)
{
    llvm::Instruction* term = header->getTerminator();
    if (term == nullptr)
        return nullptr;
    llvm::MDNode* md = term->getMetadata("slang.coro_cancel");
    if (md == nullptr)
        return nullptr;
    term->setMetadata("slang.coro_cancel", nullptr);
    if (md->getNumOperands() == 0)
        return nullptr;
    auto* cam = llvm::dyn_cast<llvm::ConstantAsMetadata>(md->getOperand(0));
    if (cam == nullptr)
        return nullptr;
    auto* ba = llvm::dyn_cast<llvm::BlockAddress>(cam->getValue());
    return ba != nullptr ? ba->getBasicBlock() : nullptr;
}

/// @brief Builds a `coro.yield` block that suspends and checks cancellation on resume.
llvm::BasicBlock* build_loop_yield_block(llvm::Function& fn,
                                         const CoroOutlineContext& cctx,
                                         llvm::BasicBlock* resume_target,
                                         llvm::BasicBlock* cancel_bb,
                                         llvm::BasicBlock* insert_before)
{
    llvm::Module& mod = *fn.getParent();
    llvm::LLVMContext& ctx = mod.getContext();
    auto* ptr_ty = llvm::PointerType::getUnqual(ctx);
    auto* i8_ty = llvm::Type::getInt8Ty(ctx);
    auto* i32_ty = llvm::Type::getInt32Ty(ctx);
    auto* void_ty = llvm::Type::getVoidTy(ctx);
    auto* i1_ty = llvm::Type::getInt1Ty(ctx);
    auto* token_ty = llvm::Type::getTokenTy(ctx);

    auto prep_yield = mod.getOrInsertFunction(
        "slang_rt_coro_prep_yield",
        llvm::FunctionType::get(void_ty, {ptr_ty}, false));
    auto coro_suspend = mod.getOrInsertFunction(
        "llvm.coro.suspend",
        llvm::FunctionType::get(i8_ty, {token_ty, i1_ty}, false));

    auto* yield_bb =
        llvm::BasicBlock::Create(ctx, "coro.loop.yield", &fn, insert_before);
    llvm::BasicBlock* actual_resume = resume_target;
    if (cancel_bb != nullptr) {
        auto* check_bb = llvm::BasicBlock::Create(
            ctx, "coro.loop.resume_chk", &fn, insert_before);
        auto is_cancelled = mod.getOrInsertFunction(
            "slang_rt_coro_is_cancelled",
            llvm::FunctionType::get(i32_ty, {ptr_ty}, false));
        llvm::IRBuilder<> cb(check_bb);
        llvm::Value* c = cb.CreateCall(is_cancelled, {cctx.promise});
        cb.CreateCondBr(cb.CreateICmpNE(c, llvm::ConstantInt::get(i32_ty, 0)),
                        cancel_bb, resume_target);
        actual_resume = check_bb;
    }

    llvm::IRBuilder<> yb(yield_bb);
    yb.CreateCall(prep_yield, {cctx.promise});
    llvm::Value* susp = yb.CreateCall(
        coro_suspend,
        {llvm::ConstantTokenNone::get(ctx), llvm::ConstantInt::getFalse(ctx)});
    auto* sw = yb.CreateSwitch(susp, cctx.suspend_bb, 2);
    sw->addCase(llvm::ConstantInt::get(i8_ty, 0), actual_resume);
    sw->addCase(llvm::ConstantInt::get(i8_ty, 1), cctx.free_bb);
    return yield_bb;
}

/// @brief Checks whether @p L is a simple single-exit `+1` counted loop.
bool is_simple_counted_loop(llvm::Loop* L, llvm::PHINode*& out_ind,
                            llvm::Value*& out_limit,
                            llvm::CmpInst::Predicate& out_pred)
{
    llvm::BasicBlock* preheader = L->getLoopPreheader();
    llvm::BasicBlock* header = L->getHeader();
    llvm::BasicBlock* latch = L->getLoopLatch();
    llvm::BasicBlock* exit_bb = L->getUniqueExitBlock();
    if (preheader == nullptr || latch == nullptr || exit_bb == nullptr ||
        header == latch)
        return false;

    auto* br = llvm::dyn_cast<llvm::BranchInst>(header->getTerminator());
    if (br == nullptr || !br->isConditional())
        return false;
    if (br->getSuccessor(1) != exit_bb || !L->contains(br->getSuccessor(0)))
        return false;

    auto* cmp = llvm::dyn_cast<llvm::ICmpInst>(br->getCondition());
    if (cmp == nullptr || !cmp->hasOneUse())
        return false;
    const auto pred = cmp->getPredicate();
    if (pred != llvm::CmpInst::ICMP_SLT && pred != llvm::CmpInst::ICMP_ULT)
        return false;

    auto* ind_phi = llvm::dyn_cast<llvm::PHINode>(cmp->getOperand(0));
    if (ind_phi == nullptr || ind_phi->getParent() != header ||
        ind_phi->getNumIncomingValues() != 2)
        return false;
    llvm::Value* limit = cmp->getOperand(1);
    if (!L->isLoopInvariant(limit) || !ind_phi->getType()->isIntegerTy() ||
        ind_phi->getType()->getIntegerBitWidth() < 16)
        return false;

    llvm::Value* step_val = ind_phi->getIncomingValueForBlock(latch);
    auto* add = llvm::dyn_cast<llvm::BinaryOperator>(step_val);
    if (add == nullptr || add->getOpcode() != llvm::Instruction::Add)
        return false;
    auto* one = llvm::dyn_cast<llvm::ConstantInt>(add->getOperand(1));
    if (add->getOperand(0) != ind_phi || one == nullptr || !one->isOne())
        return false;

    for (const llvm::BasicBlock* bb : L->getBlocks()) {
        for (const llvm::Instruction& inst : *bb) {
            if (llvm::isa<llvm::AllocaInst>(&inst))
                return false;
            if (const auto* call = llvm::dyn_cast<llvm::CallBase>(&inst)) {
                if (call->getCalledFunction() != nullptr &&
                    call->getCalledFunction()->getName().starts_with("llvm.coro."))
                    return false;
            }
        }
    }

    out_ind = ind_phi;
    out_limit = limit;
    out_pred = pred;
    return true;
}

/// @brief Strip-mines and outlines a counted loop into a pure vectorizable helper.
bool outline_counted_loop(llvm::Function& fn, llvm::Loop* L,
                          const CoroOutlineContext& cctx,
                          llvm::PHINode* ind_phi, llvm::Value* limit_val,
                          llvm::CmpInst::Predicate pred,
                          llvm::BasicBlock* cancel_bb)
{
    llvm::BasicBlock* preheader = L->getLoopPreheader();
    llvm::BasicBlock* header = L->getHeader();
    llvm::BasicBlock* normal_exit = L->getUniqueExitBlock();

    std::vector<llvm::PHINode*> phis;
    for (auto& phi : header->phis())
        phis.push_back(&phi);

    llvm::Module& mod = *fn.getParent();
    llvm::LLVMContext& ctx = mod.getContext();
    auto* ptr_ty = llvm::PointerType::getUnqual(ctx);
    auto* i32_ty = llvm::Type::getInt32Ty(ctx);
    auto should_yield_fn = mod.getOrInsertFunction(
        "slang_rt_coro_should_yield",
        llvm::FunctionType::get(i32_ty, {ptr_ty}, false));

    llvm::IRBuilder<> eb(&fn.getEntryBlock().front());
    std::vector<llvm::AllocaInst*> state_slots;
    state_slots.reserve(phis.size());
    for (auto* phi : phis) {
        auto* slot =
            eb.CreateAlloca(phi->getType(), nullptr, phi->getName() + ".state");
        state_slots.push_back(slot);
        llvm::IRBuilder<> pb_init(preheader->getTerminator());
        pb_init.CreateStore(phi->getIncomingValueForBlock(preheader), slot);
    }

    auto* hdr_br = llvm::cast<llvm::BranchInst>(header->getTerminator());
    auto* hdr_cmp = llvm::cast<llvm::ICmpInst>(hdr_br->getCondition());
    llvm::Type* ind_ty = ind_phi->getType();

    auto* helper_enter =
        llvm::BasicBlock::Create(ctx, "helper.enter", &fn, header);
    auto* outer_hdr = llvm::BasicBlock::Create(ctx, "outer.hdr", &fn, header);
    auto* chunk_done =
        llvm::BasicBlock::Create(ctx, "chunk.done", &fn, normal_exit);
    auto* spill_yield =
        llvm::BasicBlock::Create(ctx, "spill.yield", &fn, normal_exit);
    auto* spill_done =
        llvm::BasicBlock::Create(ctx, "spill.done", &fn, normal_exit);
    llvm::BasicBlock* yield_bb = build_loop_yield_block(
        fn, cctx, helper_enter, cancel_bb, normal_exit);

    preheader->getTerminator()->replaceSuccessorWith(header, helper_enter);

    llvm::IRBuilder<> heb(helper_enter);
    std::vector<llvm::Value*> init_loads;
    init_loads.reserve(phis.size());
    for (std::size_t k = 0; k < phis.size(); ++k)
        init_loads.push_back(heb.CreateLoad(phis[k]->getType(), state_slots[k]));
    heb.CreateBr(outer_hdr);

    llvm::IRBuilder<> ob(outer_hdr);
    std::vector<llvm::PHINode*> outer_phis;
    outer_phis.reserve(phis.size());
    llvm::PHINode* outer_ind = nullptr;
    for (std::size_t k = 0; k < phis.size(); ++k) {
        auto* op = ob.CreatePHI(phis[k]->getType(), 2,
                                phis[k]->getName() + ".outer");
        op->addIncoming(init_loads[k], helper_enter);
        outer_phis.push_back(op);
        if (phis[k] == ind_phi)
            outer_ind = op;
    }
    const bool is_unsigned = pred == llvm::CmpInst::ICMP_ULT;
    llvm::Value* more =
        ob.CreateICmp(pred, outer_ind, limit_val);
    llvm::Value* rem = ob.CreateSub(limit_val, outer_ind);
    llvm::Value* stride = llvm::ConstantInt::get(ind_ty, kCoroLoopChunkStride);
    llvm::Value* clamped = ob.CreateSelect(
        ob.CreateICmp(is_unsigned ? llvm::CmpInst::ICMP_UGT
                                  : llvm::CmpInst::ICMP_SGT,
                      rem, stride),
        stride, rem);
    llvm::Value* chunk_end = ob.CreateAdd(outer_ind, clamped);
    ob.CreateCondBr(more, header, spill_done);

    for (std::size_t k = 0; k < phis.size(); ++k) {
        const int idx = phis[k]->getBasicBlockIndex(preheader);
        phis[k]->setIncomingBlock(idx, outer_hdr);
        phis[k]->setIncomingValue(idx, outer_phis[k]);
    }
    hdr_cmp->setOperand(1, chunk_end);
    hdr_br->replaceSuccessorWith(normal_exit, chunk_done);

    llvm::IRBuilder<> cdb(chunk_done);
    llvm::Value* y = cdb.CreateCall(should_yield_fn, {cctx.promise});
    cdb.CreateCondBr(
        cdb.CreateICmpNE(y, llvm::ConstantInt::get(i32_ty, 0)),
        spill_yield, outer_hdr);
    for (std::size_t k = 0; k < phis.size(); ++k)
        outer_phis[k]->addIncoming(phis[k], chunk_done);

    llvm::IRBuilder<> syb(spill_yield);
    for (std::size_t k = 0; k < phis.size(); ++k)
        syb.CreateStore(phis[k], state_slots[k]);
    syb.CreateBr(yield_bb);

    llvm::IRBuilder<> sdb(spill_done);
    for (std::size_t k = 0; k < phis.size(); ++k)
        sdb.CreateStore(outer_phis[k], state_slots[k]);
    sdb.CreateBr(normal_exit);

    llvm::IRBuilder<> neb(&normal_exit->front());
    for (std::size_t k = 0; k < phis.size(); ++k) {
        llvm::Value* reload = nullptr;
        for (auto& use : llvm::make_early_inc_range(phis[k]->uses())) {
            auto* inst = llvm::dyn_cast<llvm::Instruction>(use.getUser());
            if (inst != nullptr && inst->getParent() == normal_exit) {
                if (reload == nullptr)
                    reload = neb.CreateLoad(phis[k]->getType(), state_slots[k]);
                use.set(reload);
            }
        }
    }

    std::vector<llvm::BasicBlock*> to_extract;
    to_extract.push_back(helper_enter);
    to_extract.push_back(outer_hdr);
    for (auto* b : L->getBlocks())
        to_extract.push_back(b);
    to_extract.push_back(chunk_done);
    to_extract.push_back(spill_yield);
    to_extract.push_back(spill_done);

    llvm::DominatorTree new_dt(fn);
    llvm::CodeExtractorAnalysisCache ceac(fn);
    llvm::CodeExtractor ce(to_extract, &new_dt, false, nullptr, nullptr, nullptr,
                           false, false, nullptr, "coro_loop");
    llvm::Function* helper = ce.extractCodeRegion(ceac);
    if (helper != nullptr) {
        if (fn.hasFnAttribute(llvm::Attribute::SanitizeAddress))
            helper->addFnAttr(llvm::Attribute::SanitizeAddress);
        if (fn.hasFnAttribute(llvm::Attribute::SanitizeThread))
            helper->addFnAttr(llvm::Attribute::SanitizeThread);
        helper->addFnAttr("probe-stack", "inline-asm");
    }
    return helper != nullptr;
}

/// @brief Inserts a cooperative `should_yield` check on the latch backedge of @p L.
void instrument_loop_backedge(llvm::Function& fn, llvm::Loop* L,
                              const CoroOutlineContext& cctx,
                              llvm::BasicBlock* cancel_bb,
                              llvm::DominatorTree& dt, llvm::LoopInfo& li)
{
    llvm::BasicBlock* header = L->getHeader();
    llvm::BasicBlock* latch = L->getLoopLatch();
    if (latch == nullptr)
        return;

    llvm::BasicBlock* check_bb = nullptr;
    if (latch != header) {
        check_bb = llvm::SplitEdge(latch, header, &dt, &li);
    }
    if (check_bb == nullptr) {
        // Self-loop (`latch == header`) or non-critical direct branch: split before
        // the latch terminator (or handle conditional branch on latch).
        auto* br = llvm::dyn_cast<llvm::BranchInst>(latch->getTerminator());
        if (br != nullptr && br->isUnconditional() &&
            br->getSuccessor(0) == header) {
            check_bb = latch->splitBasicBlock(br, "coro.loop.chk");
            L->addBasicBlockToLoop(check_bb, li);
        } else if (br != nullptr && br->isConditional()) {
            const unsigned succ_idx = br->getSuccessor(0) == header ? 0 : 1;
            check_bb = llvm::SplitBlockAndInsertIfThen(
                llvm::ConstantInt::getTrue(fn.getContext()), br, false);
            (void)succ_idx;
            // Fallback: if SplitEdge failed on conditional self-loop, insert directly
            // before the branch is tricky; SplitEdge only fails for self-loops with 1
            // predecessor when latch==header, which is handled above when unconditional.
            if (check_bb == nullptr)
                return;
        } else {
            return;
        }
    }

    llvm::Module& mod = *fn.getParent();
    llvm::LLVMContext& ctx = mod.getContext();
    auto* ptr_ty = llvm::PointerType::getUnqual(ctx);
    auto* i32_ty = llvm::Type::getInt32Ty(ctx);
    auto should_yield_fn = mod.getOrInsertFunction(
        "slang_rt_coro_should_yield",
        llvm::FunctionType::get(i32_ty, {ptr_ty}, false));

    llvm::BasicBlock* yield_bb =
        build_loop_yield_block(fn, cctx, header, cancel_bb, header);

    check_bb->getTerminator()->eraseFromParent();
    llvm::IRBuilder<> eb(check_bb);
    llvm::Value* y = eb.CreateCall(should_yield_fn, {cctx.promise});
    eb.CreateCondBr(eb.CreateICmpNE(y, llvm::ConstantInt::get(i32_ty, 0)),
                    yield_bb, header);
}

/// @brief Outlines counted non-suspending loops and instruments uncounted/suspending loops in `$coro` functions.
struct CoroLoopOutlinePass : llvm::PassInfoMixin<CoroLoopOutlinePass> {
    llvm::PreservedAnalyses run(llvm::Function& fn,
                                llvm::FunctionAnalysisManager& fam)
    {
        if (!fn.hasFnAttribute(llvm::Attribute::PresplitCoroutine))
            return llvm::PreservedAnalyses::all();
        const auto cctx = find_coro_context(fn);
        if (!cctx.has_value())
            return llvm::PreservedAnalyses::all();

        auto& li = fam.getResult<llvm::LoopAnalysis>(fn);
        auto& se = fam.getResult<llvm::ScalarEvolutionAnalysis>(fn);
        auto& dt = fam.getResult<llvm::DominatorTreeAnalysis>(fn);

        std::vector<llvm::Loop*> outer_loops(li.begin(), li.end());
        bool changed = false;

        for (llvm::Loop* L : outer_loops) {
            llvm::BasicBlock* cancel_bb = take_cancel_block(L->getHeader());
            const bool suspends = loop_contains_suspend(L);
            const unsigned trip = se.getSmallConstantTripCount(L);
            if (!suspends && trip > 0 && trip <= kCoroLoopChunkStride)
                continue;

            llvm::PHINode* ind_phi = nullptr;
            llvm::Value* limit_val = nullptr;
            llvm::CmpInst::Predicate pred = llvm::CmpInst::ICMP_SLT;
            if (!suspends &&
                is_simple_counted_loop(L, ind_phi, limit_val, pred) &&
                outline_counted_loop(fn, L, *cctx, ind_phi, limit_val, pred,
                                     cancel_bb)) {
                dt.recalculate(fn);
                changed = true;
                continue;
            }
            instrument_loop_backedge(fn, L, *cctx, cancel_bb, dt, li);
            dt.recalculate(fn);
            changed = true;
        }

        // Clear any remaining `"slang.coro_cancel"` metadata (e.g. from inner loops)
        // before removing unreachable `for.coro_cancel` blocks, so no `BlockAddress`
        // survives into CoroSplit.
        for (auto& bb : fn) {
            if (auto* term = bb.getTerminator()) {
                if (term->getMetadata("slang.coro_cancel") != nullptr)
                    term->setMetadata("slang.coro_cancel", nullptr);
            }
        }

        // Remove any unused `for.coro_cancel` blocks (e.g. small constant loops at -O0).
        std::vector<llvm::BasicBlock*> dead;
        for (auto& bb : fn) {
            if (bb.getName().starts_with("for.coro_cancel") &&
                bb.hasNPredecessors(0))
                dead.push_back(&bb);
        }
        for (auto* bb : dead) {
            bb->eraseFromParent();
            changed = true;
        }

        return changed ? llvm::PreservedAnalyses::none()
                       : llvm::PreservedAnalyses::all();
    }
};

} // namespace

std::expected<void, std::string>
run_optimization_pipeline(llvm::Module& module, OptLevel level,
                          support::Logger* logger, Sanitizer sanitizer,
                          bool thin_prelink)
{
    support::ScopedPhaseTimer timer(logger, support::LogCategory::Codegen,
                                    "pass_pipeline");

    probe_stack(module);
    if (sanitizer != Sanitizer::None) {
        // Where the shadow memory lies depends on the target.
        module.setTargetTriple(
            llvm::Triple(target_triple()));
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
    // LLVM's defaults leave both vectorizers off; Clang and the LTO backend
    // turn them on from -O2, and so must a build of the whole program, or it
    // would be slower than one linked by ThinLTO.
    llvm::PipelineTuningOptions tuning;
    const bool vectorize = level == OptLevel::O2 || level == OptLevel::O3;
    tuning.LoopVectorization = vectorize;
    tuning.SLPVectorization = vectorize;
    // The target's costs and registers guide inlining, unrolling and
    // vectorizing; the module gets its layout so that they agree.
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
        llvm::FunctionPassManager pre_coro_fpm;
        pre_coro_fpm.addPass(llvm::PromotePass());
        pre_coro_fpm.addPass(llvm::LoopSimplifyPass());
        pre_coro_fpm.addPass(CoroLoopOutlinePass());
        coro_pm.addPass(
            llvm::createModuleToFunctionPassAdaptor(std::move(pre_coro_fpm)));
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

    llvm::ModulePassManager mpm =
        thin_prelink && level != OptLevel::O0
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
