/// @file
/// @brief Lets loops in coroutines notice in time that they should yield.

#include "coro_loops.hpp"

#include "coro_loop_budget.hpp"
#include "coro_loop_costs.hpp"
#include "coro_loop_outline.hpp"
#include "coro_loop_saves.hpp"
#include "coro_loop_site.hpp"

#include <llvm/ADT/PostOrderIterator.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/Analysis/ScalarEvolution.h>
#include <llvm/IR/CFG.h>
#include <llvm/IR/Dominators.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/PatternMatch.h>
#include <llvm/Transforms/Utils/BasicBlockUtils.h>
#include <llvm/Transforms/Utils/PromoteMemToReg.h>

#include <optional>
#include <vector>

namespace slang::codegen {

namespace {

/// @brief A question that stays, with what a turn of its loop uses up.
struct Limit {
  LoopQuestion question;
  std::uint64_t units;
};

/// @brief Reads the question at the end of a block, if it has the expected shape.
/// @param head Block to look at.
/// @return The question, or nothing.
std::optional<LoopQuestion> find_question(llvm::BasicBlock& head) {
  using namespace llvm::PatternMatch;
  llvm::Value* answer = nullptr;
  llvm::BasicBlock* yield = nullptr;
  llvm::BasicBlock* turn = nullptr;
  if (!match(head.getTerminator(),
             m_Br(m_OneUse(m_SpecificICmp(llvm::CmpInst::ICMP_NE, m_Value(answer), m_Zero())),
                  yield, turn)))
    return std::nullopt;
  auto* call = llvm::dyn_cast<llvm::CallInst>(answer);
  if (call == nullptr || call->getCalledFunction() == nullptr ||
      call->getCalledFunction()->getName() != llvm::StringRef(kShouldYieldFn.text()) ||
      !call->hasOneUse() || &*head.getFirstNonPHIOrDbg() != call ||
      yield->getSinglePredecessor() != &head)
    return std::nullopt;
  llvm::SmallVector<llvm::BasicBlock*, 2> before(llvm::predecessors(turn));
  if (before.size() != 2 || (before[0] != &head && before[1] != &head))
    return std::nullopt;
  return LoopQuestion{.head = &head,
                      .call = call,
                      .yield = yield,
                      .back = before[0] == &head ? before[1] : before[0],
                      .turn = turn};
}

/// @brief Decides which loops keep their question and removes the others.
/// @param fn Coroutine.
/// @param counts Bounds of the module's functions.
/// @param functions Analyses of the functions.
/// @return The questions that stay.
std::vector<Limit> choose_limits(llvm::Function& fn, InstructionCounts& counts,
                                 llvm::FunctionAnalysisManager& functions) {
  const auto& loops = functions.getResult<llvm::LoopAnalysis>(fn);
  LoopCosts costs(counts, functions.getResult<llvm::ScalarEvolutionAnalysis>(fn),
                  functions.getResult<llvm::DominatorTreeAnalysis>(fn));
  std::vector<Limit> limits;
  std::vector<LoopQuestion> needless;
  for (llvm::BasicBlock& block : fn) {
    const auto question = find_question(block);
    // A body that always leaves makes no loop.
    if (question && !loops.isLoopHeader(&block))
      needless.push_back(*question);
  }

  // Inner loops first: what they use up counts for the outer ones.
  const auto nest = loops.getLoopsInPreorder();
  for (const llvm::Loop* loop : llvm::reverse(nest)) {
    const auto question = find_question(*loop->getHeader());
    if (!question || loop->getLoopPreheader() == nullptr)
      continue;
    if (costs.is_short(*loop, *question))
      needless.push_back(*question);
    else
      limits.push_back({.question = *question, .units = costs.units_per_turn(*loop, *question)});
  }
  for (const LoopQuestion& question : needless)
    drop_question(question);

  // The repair of values looks at all ways into a block; dead ones confuse it.
  if (llvm::EliminateUnreachableBlocks(fn) || !needless.empty())
    functions.invalidate(fn, llvm::PreservedAnalyses::none());
  return limits;
}

/// @brief Gives the loops of each nest a common budget.
/// @param fn Coroutine.
/// @param limits Questions that stay.
/// @param loops Loops of @p fn, not kept up to date.
/// @return Where the loops yield.
std::vector<YieldPoint> spread_budget(llvm::Function& fn, const std::vector<Limit>& limits,
                                      const llvm::LoopInfo& loops) {
  llvm::IRBuilder<> at_start(&fn.getEntryBlock(), fn.getEntryBlock().begin());
  llvm::Type* left_ty = at_start.getInt64Ty();
  llvm::AllocaInst* budget = at_start.CreateAlloca(left_ty, nullptr, "turn.budget");
  llvm::SmallPtrSet<const llvm::Loop*, 8> started;
  std::vector<YieldPoint> points;
  for (const Limit& limit : limits) {
    llvm::Loop& loop = *loops.getLoopFor(limit.question.head);
    llvm::Loop* nest = loop.getOutermostLoop();
    llvm::BasicBlock* before = nest->getLoopPreheader();
    if (started.insert(nest).second)
      llvm::IRBuilder<>(before->getTerminator())
          .CreateStore(llvm::ConstantInt::get(left_ty, kTurnBudget), budget);
    points.push_back(limit_loop(loop, limit.question, limit.units, *budget));
  }
  llvm::DominatorTree dominators(fn);
  llvm::PromoteMemToReg({budget}, dominators);
  return points;
}

/// @brief Places the questions of one coroutine.
/// @param fn Coroutine that is not split yet.
/// @param counts Bounds of the module's functions.
/// @param functions Analyses of the functions.
void place_questions(llvm::Function& fn, InstructionCounts& counts,
                     llvm::FunctionAnalysisManager& functions, bool outline_chunks) {
  const std::vector<Limit> limits = choose_limits(fn, counts, functions);
  if (limits.empty()) {
    if (outline_chunks) {
      outline_loop_chunks(fn);
      functions.invalidate(fn, llvm::PreservedAnalyses::none());
    }
    return;
  }
  const std::vector<YieldPoint> points =
      spread_budget(fn, limits, functions.getResult<llvm::LoopAnalysis>(fn));
  if (outline_chunks)
    outline_loop_chunks(fn);
  functions.invalidate(fn, llvm::PreservedAnalyses::none());
  save_where_loops_yield(fn, points, functions.getResult<llvm::LoopAnalysis>(fn));
}

} // namespace

llvm::PreservedAnalyses CoroLoopsPass::run(llvm::Module& module,
                                           llvm::ModuleAnalysisManager& analyses) {
  auto& functions =
      analyses.getResult<llvm::FunctionAnalysisManagerModuleProxy>(module).getManager();
  InstructionCounts counts;
  std::vector<llvm::Function*> coros;
  for (llvm::Function& fn : module) {
    if (fn.isPresplitCoroutine())
      coros.push_back(&fn);
  }
  for (llvm::Function* fn : coros)
    place_questions(*fn, counts, functions, outline_chunks);
  return llvm::PreservedAnalyses::none();
}

llvm::PreservedAnalyses CoroLoopsCleanupPass::run(llvm::Module& module,
                                                  llvm::ModuleAnalysisManager&) {
  remove_saved_copies(module);
  strip_coro_alias_hints(module);
  return llvm::PreservedAnalyses::none();
}

} // namespace slang::codegen
