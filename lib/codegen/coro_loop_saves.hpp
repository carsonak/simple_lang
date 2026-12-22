/// @file
/// @brief Keeps the variables of a loop in registers although it can yield.
///
/// LLVM stores a value that is alive while a coroutine is stopped into its frame
/// where the value is computed, and loads it wherever it is used. In a loop both
/// happen on each turn. Here the value is copied in the block that yields, and
/// the loop goes on with the copy. Then only the copy is alive while the
/// coroutine is stopped, and only the way through the yield touches the frame.

#ifndef SLANG_LIB_CODEGEN_CORO_LOOP_SAVES_HPP
#define SLANG_LIB_CODEGEN_CORO_LOOP_SAVES_HPP

#include "coro_loop_site.hpp"

#include <llvm/ADT/ArrayRef.h>

namespace llvm {
class Function;
class LoopInfo;
class Module;
} // namespace llvm

namespace slang::codegen {

/// @brief Copies what loops still need where they yield, see the file's description.
///
/// Values from outside a nest that nothing in it uses are left to LLVM: they
/// are stored once, before the nest. Addresses of variables that lie in the frame
/// anyway are left out as well; a copy would hide from LLVM what they point to.
/// The copies are calls of `llvm.ssa.copy`; remove_saved_copies() has to follow once
/// the coroutines are split.
/// @param fn Coroutine before it is split.
/// @param points All places where loops of @p fn yield.
/// @param loops Loops of @p fn as they are now.
void save_where_loops_yield(llvm::Function& fn,
                            llvm::ArrayRef<YieldPoint> points,
                            const llvm::LoopInfo& loops);

/// @brief Puts the copied values back in place of the copies.
/// @param module Module whose coroutines are split.
void remove_saved_copies(llvm::Module& module);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CORO_LOOP_SAVES_HPP
