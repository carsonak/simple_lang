/// @file
/// @brief Active function lowering state (allocas, cleanups, control targets).

#ifndef SLANG_LIB_CODEGEN_STATE_FN_HPP
#define SLANG_LIB_CODEGEN_STATE_FN_HPP

#include "scope_exits.hpp"

#include "slang/hir/fwd.hpp"

#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Type.h>

#include <cstddef>
#include <vector>

namespace slang::codegen {

using namespace slang::hir;

/// @brief Per-function LLVM emission state: locals, cleanups, regions, and loops.
struct FnState {
  /// Function being emitted.
  const HirFunction* cur_hir_fn_ = nullptr;
  /// The same, or a helper.
  llvm::Function* cur_llvm_fn_ = nullptr;
  /// Address of each local.
  std::vector<llvm::AllocaInst*> local_slots_;
  std::vector<llvm::AllocaInst*> alias_slots_; ///< Address of borrowed locals.
  std::vector<llvm::AllocaInst*> local_flags_; ///< Ownership flag per local.
  std::vector<Cleanup> cleanups_;              ///< Pending scope-exit work.
  const HirExpr* block_lived_ = nullptr;       ///< Temporary extended to its block.
  /// Region blocks around each local's declaration.
  std::vector<std::size_t> local_region_depth_;
  /// Type of each local.
  std::vector<llvm::Type*> local_types_;
  /// Holds the region in use.
  llvm::AllocaInst* active_region_slot_ = nullptr;
  /// Targets of `break` and the like.
  std::vector<ControlTarget> control_stack_;

  /// @name While a coroutine function is emitted, see coroutine_frame.hpp
  /// @{
  bool in_coro_ = false;                        ///< False in plain functions and helpers.
  bool coro_has_begun_ = true;                  ///< False in the part before the body.
  llvm::AllocaInst* coro_header_ = nullptr;     ///< FrameHeader, first in the frame.
  llvm::AllocaInst* coro_operation_ = nullptr;  ///< Room for one operation that waits.
  llvm::Value* coro_result_ = nullptr;          ///< Where the result goes.
  llvm::Value* coro_id_ = nullptr;              ///< Token of `llvm.coro.id`.
  llvm::Value* coro_handle_ = nullptr;          ///< Result of `llvm.coro.begin`.
  llvm::BasicBlock* coro_end_bb_ = nullptr;     ///< The function has ended.
  llvm::BasicBlock* coro_free_bb_ = nullptr;    ///< The frame is destroyed.
  llvm::BasicBlock* coro_suspend_bb_ = nullptr; ///< The thread leaves the function.
                                                /// @}

  /// @name While inlining an `@[inline]` suspending wrapper into a coroutine caller
  /// @{
  llvm::BasicBlock* inline_return_bb_ = nullptr;   ///< Continuation block after an inlined return.
  llvm::AllocaInst* inline_result_slot_ = nullptr; ///< Result slot for an inlined return value.
  std::size_t inline_cleanup_base_ = 0;            ///< Caller cleanup depth preserved on return.
  std::vector<const HirFunction*> inlining_fns_;   ///< Active inline stack to prevent recursion.
                                                   /// @}
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_STATE_FN_HPP
