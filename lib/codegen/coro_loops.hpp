/// @file
/// @brief Lets loops in coroutines notice in time that they should yield or were cancelled, while
///        hot loops keep their speed.
///
/// **What comes in.** `Coroutines::begin_loop_check()` puts a question at the head of every loop of
/// a coroutine: `slang_rt_coro_should_yield(frame)`. Yes leads to code that stops the coroutine
/// and, when it goes on, either leaves the function (cancelled) or begins the turn. That code is
/// right, but slow: a call on every turn, and variables that live in the coroutine's frame.
///
/// **What this pass does.** It runs on coroutines before LLVM splits them.
///
/// 1. *Budget* (`coro_loop_budget.hpp`). All loops of a nest share one budget. Turns use it up;
///    when it is gone, the loop asks and gets a new one. So a loop runs in stretches without a
///    call, which LLVM vectorizes like any other loop.
/// 2. *Costs* (`coro_loop_costs.hpp`). A turn with much work counts for more. A loop is left
///    without a question only when it is provably short; its turns then count for the loop around
///    it.
/// 3. *Saves* (`coro_loop_saves.hpp`). Values that the loop needs after a yield are copied where it
///    yields, not where they are computed. Only the copies are alive while the coroutine is
///    stopped, so only they go to the frame.
///
/// **Bound.** Between two questions, a nest of depth `d` runs at most `d * kTurnBudget` units, and
/// the turn that uses up the budget. The depth counts because a loop with a fixed limit subtracts
/// its turns only when it is left: each loop that is running can have one budget of turns the
/// others do not know of. A unit is up to `kInstructionsPerUnit` LLVM instructions as the compiler
/// emitted them, with those of called functions. That makes about half a million instructions for
/// each level, well below 1 ms unless most of them miss the cache. A call to a function that
/// nothing bounds uses up the whole budget: the next turn asks. The call itself cannot be
/// interrupted: ordinary calls run the plain function, which has no questions.
///
/// **Other units.** A function of another unit is only declared here. Its bound comes from the
/// checked program (`hir::bound_work()`) as an attribute of the declaration.
///
/// **What it relies on.** Nothing of how the runtime schedules: only the name of the function that
/// answers, and the shape that begin_loop_check() emits. A question that has lost this shape stays
/// as it is, slow and right.
///
/// **Rejected.** Moving the loops to a helper function that returns in order to yield: only the
/// innermost loop can be cut that way without a call on each of its runs, every value has to be
/// passed through memory by hand, and re-entering a nest in the middle needs the same repair of
/// values as here. A budget for each loop: the bound multiplies with the depth of the nest, instead
/// of growing by one budget a level. Counting every turn: 1.1 to 1.8 times as slow in small loops.

#ifndef SLANG_LIB_CODEGEN_CORO_LOOPS_HPP
#define SLANG_LIB_CODEGEN_CORO_LOOPS_HPP

#include "runtime_functions.hpp"

#include <llvm/IR/PassManager.h>

#include <cstdint>
#include <string_view>

namespace llvm {
class Module;
} // namespace llvm

namespace slang::codegen {

/// @brief Runtime function that tells a coroutine whether to yield now; not 0 means yes.
inline constexpr RuntimeName kShouldYieldFn = "slang_rt_coro_should_yield";

/// @brief Units of work that all loops of a nest share between two questions.
inline constexpr std::uint64_t kTurnBudget = 8192;

/// @brief Instructions that count as one unit. A turn counts for at least one.
inline constexpr std::uint64_t kInstructionsPerUnit = 64;

/// @brief Places the questions of all coroutines in a module, see the file's description.
///
/// Needs variables in registers (`PromotePass`) and loops in LLVM's simplified form
/// (`LoopSimplifyPass`), and has to run before `CoroSplitPass`.
struct CoroLoopsPass : llvm::PassInfoMixin<CoroLoopsPass> {
  /// @brief Whether to outline yield-free memory-writing loop chunks into plain helpers.
  bool outline_chunks = false;

  /// @brief Constructs the pass.
  /// @param outline True when optimizing (`-O1`..`-O3`) to outline hot loop chunks.
  explicit CoroLoopsPass(bool outline = false) noexcept : outline_chunks(outline) {}

  /// @brief Runs the pass.
  /// @param module Module whose coroutines are not split yet.
  /// @param analyses Analyses of the module.
  /// @return What is still valid afterwards.
  llvm::PreservedAnalyses run(llvm::Module& module, llvm::ModuleAnalysisManager& analyses);

  /// @brief Tells LLVM to run the pass at -O0 too.
  /// @return Always `true`.
  static bool isRequired() {
    return true;
  }
};

/// @brief Removes what `CoroLoopsPass` needs only until `CoroSplitPass` has run.
struct CoroLoopsCleanupPass : llvm::PassInfoMixin<CoroLoopsCleanupPass> {
  /// @brief Runs the pass.
  /// @param module Module whose coroutines are split.
  /// @param analyses Analyses of the module.
  /// @return What is still valid afterwards.
  llvm::PreservedAnalyses run(llvm::Module& module, llvm::ModuleAnalysisManager& analyses);

  /// @brief Tells LLVM to run the pass at -O0 too.
  /// @return Always `true`.
  static bool isRequired() {
    return true;
  }
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CORO_LOOPS_HPP
