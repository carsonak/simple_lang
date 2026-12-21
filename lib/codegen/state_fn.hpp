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
    std::size_t thunk_counter_ = 0; ///< Number of the next coroutine thunk.

    // Active `$coro` emission state (`in_coro_ == false` for plain functions and helpers).
    bool in_coro_ = false;                        ///< True while emitting a `$coro` body.
    llvm::AllocaInst* coro_promise_ = nullptr;    ///< Entry-block `SlangTask` promise alloca.
    llvm::Value* coro_ret_slot_ = nullptr;        ///< Caller return slot (`arg 0`), or null.
    llvm::BasicBlock* coro_final_bb_ = nullptr;   ///< Final suspend block.
    llvm::BasicBlock* coro_free_bb_ = nullptr;    ///< `llvm.coro.free` + `slang_rt_coro_free`.
    llvm::BasicBlock* coro_suspend_bb_ = nullptr; ///< `llvm.coro.end` + `ret ptr %promise`.
    llvm::Instruction* coro_init_anchor_ = nullptr; ///< Insertion anchor dominated by `coro.begin`.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_STATE_FN_HPP
