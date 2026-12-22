/// @file
/// @brief Makes a loop ask whether to yield only when its budget is used up.

#include "coro_loop_budget.hpp"

#include "coro_loops.hpp"

#include <llvm/Analysis/LoopInfo.h>
#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/CFG.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/Transforms/Utils/BasicBlockUtils.h>

#include <algorithm>

namespace slang::codegen {

namespace {

/// @brief Removes the comparison and the branch that use an answer.
/// @param question Question whose head gets another end.
void remove_branch(const LoopQuestion& question)
{
    auto* branch = llvm::cast<llvm::BranchInst>(question.head->getTerminator());
    auto* is_yes = llvm::cast<llvm::Instruction>(branch->getCondition());
    branch->eraseFromParent();
    is_yes->eraseFromParent();
}

/// @brief Lets a loop go on at @p entry after the question, with and without a yield.
/// @param question The question.
/// @param before Block that enters the loop from outside.
/// @param entry New block between @p before and the head.
/// @param ask Block that asks; already branches to @p entry.
void go_on_at(const LoopQuestion& question, llvm::BasicBlock& before,
              llvm::BasicBlock& entry, llvm::BasicBlock& ask)
{
    question.turn->removePredecessor(question.back);
    question.back->getTerminator()->replaceSuccessorWith(question.turn, &entry);

    // Nothing of the turn has run, so every variable is as the head had it.
    for (llvm::PHINode& phi : question.head->phis()) {
        auto* merged = llvm::PHINode::Create(
            phi.getType(), 3, phi.getName() + ".entry", entry.begin());
        const int at = phi.getBasicBlockIndex(&entry);
        merged->addIncoming(phi.getIncomingValue(static_cast<unsigned>(at)),
                            &before);
        merged->addIncoming(&phi, &ask);
        merged->addIncoming(&phi, question.back);
        phi.setIncomingValue(static_cast<unsigned>(at), merged);
    }
}

/// @brief Tells whether a block does nothing but decide if the loop goes on.
/// @param turn First block of the turn.
/// @param loop The loop.
/// @return `true` when running the block and dropping the result changes nothing.
bool only_tests(llvm::BasicBlock& turn, const llvm::Loop& loop)
{
    const auto* branch = llvm::dyn_cast<llvm::BranchInst>(turn.getTerminator());
    if (branch == nullptr || !branch->isConditional() ||
        loop.contains(branch->getSuccessor(0)) ==
            loop.contains(branch->getSuccessor(1)))
        return false;
    return std::ranges::all_of(turn, [&](const llvm::Instruction& inst) {
        return &inst == branch ||
               (!llvm::isa<llvm::PHINode>(inst) && !inst.mayHaveSideEffects() &&
                !inst.isVolatile());
    });
}

/// @brief Joins the loop's own test with the test of the budget, see limit_loop().
/// @param question Question of the loop; its head ends with `within ? turn : ask`.
/// @param loop The loop.
/// @param within Whether budget is left.
/// @param ask Block that asks.
void join_tests(const LoopQuestion& question, const llvm::Loop& loop,
                llvm::Value* within, llvm::BasicBlock& ask)
{
    llvm::BasicBlock& head = *question.head;
    llvm::BasicBlock& turn = *question.turn;
    auto* test = llvm::cast<llvm::BranchInst>(turn.getTerminator());
    const bool stays_on_true = loop.contains(test->getSuccessor(0));
    llvm::BasicBlock* body = test->getSuccessor(stays_on_true ? 0 : 1);
    llvm::BasicBlock* exit = test->getSuccessor(stays_on_true ? 1 : 0);

    auto* leave = llvm::BasicBlock::Create(head.getContext(), "for.leave",
                                           head.getParent(), &ask);
    llvm::Instruction* cut = head.getTerminator();
    head.splice(cut->getIterator(), &turn, turn.begin(), test->getIterator());

    llvm::IRBuilder<> at_head(cut);
    llvm::Value* stays = stays_on_true
                             ? test->getCondition()
                             : at_head.CreateNot(test->getCondition());
    at_head.CreateCondBr(at_head.CreateAnd(stays, within), body, leave);
    cut->eraseFromParent();
    llvm::IRBuilder<>(leave).CreateCondBr(within, exit, &ask);

    body->replacePhiUsesWith(&turn, &head);
    exit->replacePhiUsesWith(&turn, leave);
    test->eraseFromParent();
    turn.eraseFromParent();
}

} // namespace

YieldPoint limit_loop(llvm::Loop& loop, const LoopQuestion& question,
                      std::uint64_t units, llvm::AllocaInst& budget)
{
    llvm::BasicBlock& head = *question.head;
    llvm::LLVMContext& ctx = head.getContext();
    const llvm::DebugLoc line = question.call->getDebugLoc();
    llvm::BasicBlock* before = loop.getLoopPreheader();
    llvm::BasicBlock* entry = llvm::SplitEdge(before, &head);
    entry->setName("for.entry");
    auto* ask = llvm::BasicBlock::Create(ctx, "for.ask", head.getParent(),
                                         question.yield);

    remove_branch(question);
    llvm::IRBuilder<> at_head(&head);
    at_head.SetCurrentDebugLocation(line);
    llvm::Type* count_ty = budget.getAllocatedType();
    llvm::Value* used = at_head.CreateLoad(count_ty, &budget, "used");
    llvm::Value* within = at_head.CreateICmpULT(
        used, llvm::ConstantInt::get(count_ty, kTurnBudget), "within");
    at_head.CreateStore(
        at_head.CreateNUWAdd(used, llvm::ConstantInt::get(count_ty, units)),
        &budget);
    at_head.CreateCondBr(within, question.turn, ask);

    llvm::IRBuilder<> at_ask(ask);
    at_ask.SetCurrentDebugLocation(line);
    question.call->moveBefore(*ask, ask->end());
    at_ask.CreateStore(llvm::ConstantInt::get(count_ty, 0), &budget);
    at_ask.CreateCondBr(
        at_ask.CreateIsNotNull(question.call), question.yield, entry,
        llvm::MDBuilder(ctx).createUnlikelyBranchWeights());
    question.yield->replacePhiUsesWith(&head, ask);

    go_on_at(question, *before, *entry, *ask);
    if (only_tests(*question.turn, loop))
        join_tests(question, loop, within, *ask);
    return {.yield = question.yield, .back = question.back};
}

void drop_question(const LoopQuestion& question)
{
    question.yield->removePredecessor(question.head);
    remove_branch(question);
    question.call->eraseFromParent();
    llvm::IRBuilder<>(question.head).CreateBr(question.turn);
}

} // namespace slang::codegen
