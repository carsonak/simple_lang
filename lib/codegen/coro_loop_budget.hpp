/// @file
/// @brief Makes a loop ask whether to yield only when its budget is used up.

#ifndef SLANG_LIB_CODEGEN_CORO_LOOP_BUDGET_HPP
#define SLANG_LIB_CODEGEN_CORO_LOOP_BUDGET_HPP

#include "coro_loop_site.hpp"

#include <cstdint>

namespace llvm {
class AllocaInst;
class Loop;
} // namespace llvm

namespace slang::codegen {

/// @brief Cuts a loop into stretches that ask nothing.
///
/// Before, each turn asks. After, with `left` in @p budget:
///
///     entry: goto head                    // an own block, outside the stretch
///     head:  within = left >= units; left -= units
///            if within && <the loop goes on> goto body
///            if within goto exit          // the loop ended by itself
///     ask:   left = kTurnBudget
///            if should_yield() yield
///            goto entry
///
/// The loop's own test moves up into the head when that is harmless, so that the stretch has a
/// single exit with a trip count that LLVM can compute. Otherwise the stretch has two exits. The
/// cut lies before anything a turn does, so nothing runs twice, and a loop that runs zero times
/// takes the same way out.
///
/// A loop that counts by one towards a fixed limit gets a nearer limit instead, and pays nothing on
/// its turns. It subtracts them from `left` when it is left, so loops inside it do not see them
/// yet: see the bound in `coro_loops.hpp`.
/// @param loop Loop in simplified form.
/// @param question Its question; the call is replaced.
/// @param units What one turn uses up, at most `kTurnBudget`.
/// @param budget Slot shared by the loops of the nest, set to `kTurnBudget` before it.
/// @return Where the loop yields now.
YieldPoint limit_loop(llvm::Loop& loop, const LoopQuestion& question, std::uint64_t units,
                      llvm::AllocaInst& budget);

/// @brief Removes a question; the loop never yields then.
/// @param question Question to remove. Blocks that only yield become unreachable.
void drop_question(const LoopQuestion& question);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CORO_LOOP_BUDGET_HPP
