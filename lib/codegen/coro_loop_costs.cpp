/// @file
/// @brief Upper bounds for the work in the turns of a loop.

#include "coro_loop_costs.hpp"

#include "coro_loops.hpp"

#include "slang/hir/work_bounds.hpp"

#include <llvm/Analysis/CFG.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/Analysis/ScalarEvolution.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Dominators.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/Intrinsics.h>

#include <algorithm>

namespace slang::codegen {

namespace {

/// @brief What a call into the runtime counts for: 1024 of them use up a budget.
constexpr std::uint64_t kRuntimeCallInstructions = hir::kRuntimeCallWork;
static_assert(kRuntimeCallInstructions * 1024 == kTurnBudget * kInstructionsPerUnit);

/// @brief Attribute of a function that holds its bound.
constexpr const char* kWorkBound = "slang-work-bound";

/// @brief Loops with at most this many instructions in all need no question.
constexpr std::uint64_t kShortLoopInstructions = kTurnBudget * kInstructionsPerUnit / 128;

/// @brief Adds two bounds.
std::uint64_t plus(std::uint64_t a, std::uint64_t b) {
  return std::min(a + b, InstructionCounts::kUnbounded);
}

/// @brief Multiplies two bounds; neither is above `kUnbounded`.
std::uint64_t times(std::uint64_t a, std::uint64_t b) {
  if (a == 0 || b == 0)
    return 0;
  return a > InstructionCounts::kUnbounded / b ? InstructionCounts::kUnbounded : a * b;
}

/// @brief Bounds a call that copies or fills memory: 16 bytes for each instruction.
std::uint64_t memory_instructions(const llvm::MemIntrinsic& call) {
  if (const auto* bytes = llvm::dyn_cast<llvm::ConstantInt>(call.getLength()))
    return 1 + bytes->getLimitedValue(InstructionCounts::kUnbounded) / 16;
  return kRuntimeCallInstructions;
}

/// @brief Tells whether a loop stops the coroutine for another reason than its question.
bool stops_otherwise(const llvm::Loop& loop, const LoopQuestion& question,
                     const llvm::DominatorTree& dominators) {
  return std::ranges::any_of(loop.blocks(), [&](const llvm::BasicBlock* block) {
    return !dominators.dominates(question.yield, block) &&
           std::ranges::any_of(*block, [](const llvm::Instruction& inst) {
             const auto* call = llvm::dyn_cast<llvm::IntrinsicInst>(&inst);
             return call != nullptr && call->getIntrinsicID() == llvm::Intrinsic::coro_suspend;
           });
  });
}

} // namespace

void set_work_bound(llvm::Function& function, std::uint32_t instructions) {
  if (instructions != 0)
    function.addFnAttr(kWorkBound, llvm::Twine(instructions).str());
}

std::uint64_t InstructionCounts::of_call(const llvm::CallBase& call) {
  if (call.doesNotReturn())
    return 0;
  if (const auto* memory = llvm::dyn_cast<llvm::MemIntrinsic>(&call))
    return memory_instructions(*memory);
  const llvm::Function* callee = call.getCalledFunction();
  if (callee == nullptr)
    return kUnbounded;
  if (callee->isIntrinsic() || callee->getName() == llvm::StringRef(kShouldYieldFn.text()))
    return 1;
  if (callee->getName().starts_with("slang_rt_"))
    return hir::work_of_runtime_call(callee->getName());
  return of_function(*callee);
}

std::uint64_t InstructionCounts::of_block(const llvm::BasicBlock& block) {
  std::uint64_t sum = 0;
  for (const llvm::Instruction& inst : block) {
    sum = plus(sum, 1);
    if (const auto* call = llvm::dyn_cast<llvm::CallBase>(&inst))
      sum = plus(sum, of_call(*call));
  }
  return sum;
}

std::uint64_t InstructionCounts::of_function(const llvm::Function& fn) {
  // A function that is being counted calls itself in the end: unbounded.
  const auto [at, is_new] = known_.try_emplace(&fn, kUnbounded);
  if (!is_new)
    return at->second;

  // The call of a coroutine only makes its frame.
  if (fn.isPresplitCoroutine())
    return known_[&fn] = kRuntimeCallInstructions;
  if (fn.isDeclaration() || fn.isInterposable()) {
    std::uint64_t noted = 0;
    const bool is_noted = !fn.getFnAttribute(kWorkBound).getValueAsString().getAsInteger(10, noted);
    return known_[&fn] = is_noted ? noted : kUnbounded;
  }
  llvm::SmallVector<std::pair<const llvm::BasicBlock*, const llvm::BasicBlock*>> back_edges;
  llvm::FindFunctionBackedges(fn, back_edges);
  if (!back_edges.empty())
    return kUnbounded;
  std::uint64_t sum = 0;
  for (const llvm::BasicBlock& block : fn)
    sum = plus(sum, of_block(block));
  return known_[&fn] = sum;
}

std::uint64_t LoopCosts::instructions_per_turn(const llvm::Loop& loop,
                                               const LoopQuestion* question) {
  std::uint64_t sum = 0;
  for (const llvm::BasicBlock* block : loop.blocks()) {
    const bool in_inner_loop =
        std::ranges::any_of(loop, [&](const llvm::Loop* inner) { return inner->contains(block); });
    const bool yields = question != nullptr && dominators_.dominates(question->yield, block);
    if (!in_inner_loop && !yields)
      sum = plus(sum, counts_.of_block(*block));
  }
  for (const llvm::Loop* inner : loop) {
    const auto [whole, is_new] = whole_loops_.try_emplace(inner, 0);
    // Not judged before: a loop the compiler made without a question.
    if (is_new) {
      const std::uint64_t turns = evolution_.getSmallConstantMaxTripCount(inner);
      const std::uint64_t all = turns == 0 ? InstructionCounts::kUnbounded
                                           : times(turns, instructions_per_turn(*inner, nullptr));
      whole_loops_[inner] = all;
    }
    sum = plus(sum, whole_loops_[inner]);
  }
  return sum;
}

std::uint64_t LoopCosts::units_per_turn(const llvm::Loop& loop, const LoopQuestion& question) {
  const std::uint64_t instructions = instructions_per_turn(loop, &question);
  return std::clamp<std::uint64_t>((instructions + kInstructionsPerUnit - 1) / kInstructionsPerUnit,
                                   1, kTurnBudget);
}

bool LoopCosts::is_short(const llvm::Loop& loop, const LoopQuestion& question) {
  whole_loops_[&loop] = 0;
  const std::uint64_t turns = evolution_.getSmallConstantMaxTripCount(&loop);
  if (turns == 0 || !loop.isInnermost() || stops_otherwise(loop, question, dominators_))
    return false;
  const std::uint64_t all = times(turns, instructions_per_turn(loop, &question));
  if (all > kShortLoopInstructions)
    return false;
  whole_loops_[&loop] = all;
  return true;
}

} // namespace slang::codegen
