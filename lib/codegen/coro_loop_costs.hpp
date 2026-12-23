/// @file
/// @brief Upper bounds for the work in the turns of a loop.
///
/// The bounds count LLVM instructions as the compiler emitted them, all paths of a turn together.
/// They only have to be right within an order of magnitude: they decide how often a loop asks
/// whether to yield, not what it computes.

#ifndef SLANG_LIB_CODEGEN_CORO_LOOP_COSTS_HPP
#define SLANG_LIB_CODEGEN_CORO_LOOP_COSTS_HPP

#include "coro_loop_site.hpp"

#include <llvm/ADT/DenseMap.h>

#include <cstdint>

namespace llvm {
class CallBase;
class DominatorTree;
class Function;
class Loop;
class ScalarEvolution;
} // namespace llvm

namespace slang::codegen {

/// @brief Notes on a function how much a call of it takes at most, for units that only declare it.
/// @param function The function.
/// @param instructions The bound, or 0 when there is none.
void set_work_bound(llvm::Function& function, std::uint32_t instructions);

/// @brief Bounds the instructions of calls and blocks; remembers each function.
class InstructionCounts {
public:
  /// @brief Bounds one run of a block, with the functions it calls.
  /// @param block Any block.
  /// @return Instructions; `kUnbounded` when a call in it may take any time.
  std::uint64_t of_block(const llvm::BasicBlock& block);

  /// @brief Count that stands for work nothing is known about.
  static constexpr std::uint64_t kUnbounded = std::uint64_t{1} << 40;

private:
  /// @brief Bounds one call.
  std::uint64_t of_call(const llvm::CallBase& call);

  /// @brief Bounds one run of a function. Loops and recursion are unbounded.
  std::uint64_t of_function(const llvm::Function& fn);

  llvm::DenseMap<const llvm::Function*, std::uint64_t> known_;
};

/// @brief Bounds the turns of the loops in one coroutine.
class LoopCosts {
public:
  /// @brief Creates the bounds for one function.
  /// @param counts Bounds of the module's functions.
  /// @param evolution Trip counts of the function's loops.
  /// @param dominators Dominator tree of the function.
  LoopCosts(InstructionCounts& counts, llvm::ScalarEvolution& evolution,
            const llvm::DominatorTree& dominators)
      : counts_(counts), evolution_(evolution), dominators_(dominators) {}

  /// @brief Bounds one turn of a loop.
  /// @param loop Loop with a question.
  /// @param question Its question; what it does when yielding does not count.
  /// @return Units of the budget, from 1 to `kTurnBudget`. Inner loops that ask themselves are left
  ///         out: they use up the budget on their own.
  std::uint64_t units_per_turn(const llvm::Loop& loop, const LoopQuestion& question);

  /// @brief Decides whether a loop needs no question, and remembers it.
  ///
  /// That is so when it contains no other loop, stops for no other reason, and all its turns
  /// together are a small part of the budget. Call it for inner loops before outer ones: a loop
  /// without a question counts for the turn of the loop around it.
  /// @param loop Loop with a question.
  /// @param question Its question.
  /// @return `true` when the question can go.
  bool is_short(const llvm::Loop& loop, const LoopQuestion& question);

private:
  /// @brief Bounds one turn, inner loops without a question included.
  std::uint64_t instructions_per_turn(const llvm::Loop& loop, const LoopQuestion* question);

  InstructionCounts& counts_;
  llvm::ScalarEvolution& evolution_;
  const llvm::DominatorTree& dominators_;
  /// Bounds of all turns together, for loops judged so far. 0: asks itself.
  llvm::DenseMap<const llvm::Loop*, std::uint64_t> whole_loops_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CORO_LOOP_COSTS_HPP
