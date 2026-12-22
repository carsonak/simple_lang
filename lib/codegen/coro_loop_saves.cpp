/// @file
/// @brief Keeps the variables of a loop in registers although it can yield.

#include "coro_loop_saves.hpp"

#include <llvm/ADT/STLExtras.h>
#include <llvm/ADT/SmallPtrSet.h>
#include <llvm/ADT/SmallVector.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/IR/CFG.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/InstIterator.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/IntrinsicInst.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Module.h>
#include <llvm/Transforms/Utils/SSAUpdater.h>

#include <vector>

namespace slang::codegen {

namespace {

using BlockSet = llvm::SmallPtrSet<const llvm::BasicBlock*, 16>;

/// @brief Returns the block that computes a value.
/// @param value Instruction or argument.
/// @return Its block; the entry for an argument.
llvm::BasicBlock* block_of(llvm::Value& value)
{
    if (auto* inst = llvm::dyn_cast<llvm::Instruction>(&value))
        return inst->getParent();
    return &llvm::cast<llvm::Argument>(value).getParent()->getEntryBlock();
}

/// @brief Finds the blocks that a value enters because it is used there or later.
/// @param value Instruction or argument.
/// @param from Block that computes it.
/// @return The blocks, without @p from.
BlockSet blocks_reached(const llvm::Value& value, const llvm::BasicBlock& from)
{
    BlockSet reached;
    llvm::SmallVector<const llvm::BasicBlock*, 16> todo;
    for (const llvm::Use& use : value.uses()) {
        const auto* user = llvm::cast<llvm::Instruction>(use.getUser());
        const auto* phi = llvm::dyn_cast<llvm::PHINode>(user);
        todo.push_back(phi != nullptr ? phi->getIncomingBlock(use)
                                      : user->getParent());
    }
    while (!todo.empty()) {
        const llvm::BasicBlock* block = todo.pop_back_val();
        if (block == &from || !reached.insert(block).second)
            continue;
        llvm::append_range(todo, llvm::predecessors(block));
    }
    return reached;
}

/// @brief Tells whether a value may be copied, and is worth it.
bool can_be_saved(const llvm::Value& value)
{
    if (value.use_empty() || value.getType()->isTokenTy() ||
        value.getType()->isVoidTy())
        return false;
    if (const auto* call = llvm::dyn_cast<llvm::IntrinsicInst>(&value);
        call != nullptr && call->getCalledFunction()->getName().starts_with("llvm.coro."))
        return false;
    return !value.getType()->isPointerTy() ||
           !llvm::isa<llvm::AllocaInst>(value.stripInBoundsConstantOffsets());
}

/// @brief Tells whether a loop nest computes or uses a value.
bool belongs_to(const llvm::Loop& nest, const llvm::Value& value,
                const llvm::BasicBlock& from)
{
    return nest.contains(&from) || llvm::any_of(value.users(), [&](const auto* user) {
        return nest.contains(llvm::cast<llvm::Instruction>(user));
    });
}

/// @brief Copies a value at the start of a block.
///
/// Of the ways to copy, only this one stays until LLVM has split the coroutine and
/// can be found and removed then. LLVM folds a phi with one entry before it splits,
/// computes casts again after the yield, and keeps `freeze`, which hides sums from
/// the vectorizer.
llvm::CallInst* copy_at(llvm::Value& value, llvm::BasicBlock& block)
{
    llvm::IRBuilder<> at_start(&block, block.getFirstInsertionPt());
    at_start.SetCurrentDebugLocation(block.getTerminator()->getDebugLoc());
    return at_start.CreateIntrinsic(llvm::Intrinsic::ssa_copy, {value.getType()},
                                    {&value}, {}, value.getName() + ".saved");
}

/// @brief Copies one value at each yield that it has to survive.
/// @param value Instruction or argument.
/// @param points All yields of the function.
/// @param loops Loops of the function.
void save(llvm::Value& value, llvm::ArrayRef<YieldPoint> points,
          const llvm::LoopInfo& loops)
{
    llvm::BasicBlock* from = block_of(value);
    const BlockSet reached = blocks_reached(value, *from);
    llvm::SmallVector<llvm::CallInst*, 4> copies;
    llvm::SmallVector<llvm::Use*, 16> uses;
    for (llvm::Use& use : value.uses())
        uses.push_back(&use);
    for (const YieldPoint& point : points) {
        const llvm::Loop& nest = *loops.getLoopFor(point.back)->getOutermostLoop();
        // Values that the code of the yield itself computes are not alive before it.
        if (reached.contains(point.yield) && reached.contains(point.back) &&
            belongs_to(nest, value, *from))
            copies.push_back(copy_at(value, *point.yield));
    }
    if (copies.empty())
        return;

    llvm::SSAUpdater updater;
    updater.Initialize(value.getType(), value.getName());
    updater.AddAvailableValue(from, &value);
    for (llvm::CallInst* copy : copies) {
        updater.AddAvailableValue(copy->getParent(), copy);
        uses.push_back(&copy->getArgOperandUse(0));
    }
    for (llvm::Use* use : uses) {
        const auto* user = llvm::cast<llvm::Instruction>(use->getUser());
        // Behind the value in its own block, no yield lies between.
        if (user->getParent() != from || llvm::isa<llvm::PHINode>(user))
            updater.RewriteUse(*use);
    }
}

} // namespace

void save_where_loops_yield(llvm::Function& fn,
                            llvm::ArrayRef<YieldPoint> points,
                            const llvm::LoopInfo& loops)
{
    std::vector<llvm::Value*> values;
    for (llvm::Argument& arg : fn.args())
        values.push_back(&arg);
    for (llvm::Instruction& inst : llvm::instructions(fn))
        values.push_back(&inst);
    for (llvm::Value* value : values) {
        if (can_be_saved(*value))
            save(*value, points, loops);
    }
}

void remove_saved_copies(llvm::Module& module)
{
    for (llvm::Function& fn : llvm::make_early_inc_range(module)) {
        if (fn.getIntrinsicID() != llvm::Intrinsic::ssa_copy)
            continue;
        for (llvm::User* user : llvm::make_early_inc_range(fn.users())) {
            auto* copy = llvm::cast<llvm::CallInst>(user);
            copy->replaceAllUsesWith(copy->getArgOperand(0));
            copy->eraseFromParent();
        }
        fn.eraseFromParent();
    }
}

} // namespace slang::codegen
