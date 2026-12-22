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
#include <llvm/IR/PatternMatch.h>
#include <llvm/Support/MathExtras.h>
#include <llvm/Transforms/Utils/BasicBlockUtils.h>

#include <algorithm>
#include <optional>
#include <utility>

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

/// @brief The test `count < limit` or `count > limit` of a loop that counts by one.
struct CountedTest {
    llvm::ICmpInst* test;       ///< The test; its result has no other use.
    llvm::PHINode* count;       ///< Variable of the loop, in its head.
    llvm::Value* limit;         ///< Does not change in the loop.
    bool is_up;                 ///< Whether it counts up.
    bool is_signed;             ///< Whether the test compares signed numbers.
};

/// @brief Recognizes a loop that counts by one towards a limit.
/// @param question Question of the loop.
/// @param loop The loop; its first block passed only_tests().
/// @return The test, or nothing.
std::optional<CountedTest> find_counted_test(const LoopQuestion& question,
                                             const llvm::Loop& loop)
{
    using namespace llvm::PatternMatch;
    auto* branch = llvm::cast<llvm::BranchInst>(question.turn->getTerminator());
    auto* test = llvm::dyn_cast<llvm::ICmpInst>(branch->getCondition());
    if (test == nullptr || !test->hasOneUse() || !loop.contains(branch->getSuccessor(0)))
        return std::nullopt;
    const auto predicate = test->getPredicate();
    const bool is_up = llvm::ICmpInst::isLT(predicate);
    auto* count = llvm::dyn_cast<llvm::PHINode>(test->getOperand(0));
    if ((!is_up && !llvm::ICmpInst::isGT(predicate)) || count == nullptr ||
        count->getParent() != question.head ||
        !loop.isLoopInvariant(test->getOperand(1)) ||
        test->getOperand(1)->getType()->getIntegerBitWidth() < 32)
        return std::nullopt;
    llvm::Value* next = count->getIncomingValueForBlock(loop.getLoopLatch());
    if (is_up ? !match(next, m_Add(m_Specific(count), m_One()))
              : !match(next, m_Sub(m_Specific(count), m_One())) &&
                    !match(next, m_Add(m_Specific(count), m_AllOnes())))
        return std::nullopt;
    return CountedTest{.test = test,
                       .count = count,
                       .limit = test->getOperand(1),
                       .is_up = is_up,
                       .is_signed = test->isSigned()};
}

/// @brief Moves the test of a turn up into the head.
/// @param question Question of the loop; its head has no end yet.
/// @param loop The loop.
/// @return The branch of the test, in the head now.
llvm::BranchInst* test_in_head(const LoopQuestion& question, const llvm::Loop& loop)
{
    llvm::BasicBlock& head = *question.head;
    llvm::BasicBlock& turn = *question.turn;
    head.splice(head.end(), &turn);
    head.replaceSuccessorsPhiUsesWith(&turn, &head);
    turn.eraseFromParent();
    auto* test = llvm::cast<llvm::BranchInst>(head.getTerminator());
    if (!loop.contains(test->getSuccessor(0))) {
        test->setCondition(llvm::IRBuilder<>(test).CreateNot(test->getCondition()));
        test->swapSuccessors();
    }
    return test;
}

/// @brief Puts a block between the head and the exit that its test leads to.
/// @param head Head of the loop, ending with its test.
/// @param test That test: turn, or exit.
/// @return The block, without an end, and the exit.
std::pair<llvm::BasicBlock*, llvm::BasicBlock*> split_exit(llvm::BasicBlock& head,
                                                           llvm::BranchInst& test)
{
    llvm::BasicBlock* exit = test.getSuccessor(1);
    auto* leave = llvm::BasicBlock::Create(head.getContext(), "for.leave",
                                           head.getParent(), exit);
    exit->replacePhiUsesWith(&head, leave);
    test.setSuccessor(1, leave);
    return {leave, exit};
}

/// @brief What limit_loop() works on.
struct Cut {
    const LoopQuestion& question;
    const llvm::Loop& loop;
    llvm::BasicBlock& entry;   ///< Enters the head, at first and after each question.
    llvm::BasicBlock& ask;     ///< Asks and goes back to `entry`.
    llvm::AllocaInst& budget;  ///< What is left; never below 0 where a turn runs.
    std::uint64_t units;       ///< What a turn uses up.
};

/// @brief Computes `start` and @p turns more in the loop's direction, but not past
///        the limit, also when that would overflow.
llvm::Value* nearer_limit(llvm::IRBuilder<>& at, const CountedTest& counted,
                          llvm::Value& start, llvm::Value& turns)
{
    using namespace llvm;
    const auto pick = [&](Intrinsic::ID with_sign, Intrinsic::ID without_sign) {
        return counted.is_signed ? with_sign : without_sign;
    };
    const auto step = counted.is_up ? pick(Intrinsic::sadd_sat, Intrinsic::uadd_sat)
                                    : pick(Intrinsic::ssub_sat, Intrinsic::usub_sat);
    const auto nearest = counted.is_up ? pick(Intrinsic::smin, Intrinsic::umin)
                                       : pick(Intrinsic::smax, Intrinsic::umax);
    Value* reached = at.CreateBinaryIntrinsic(step, &start, &turns);
    return at.CreateBinaryIntrinsic(nearest, counted.limit, reached);
}

/// @brief Computes where a counted loop has to stop because of its budget.
///
/// Most entries of small inner loops keep their limit, so the rest is moved out of
/// the way: with the minimum in line, an inner loop of 5 turns took 1.4 times as
/// long.
/// @param cut The loop.
/// @param counted Its test.
/// @param start The loop's variable at the entry.
/// @return The new limit, at the end of the entry.
llvm::Value* limit_at_entry(const Cut& cut, const CountedTest& counted,
                            llvm::Value& start)
{
    llvm::Instruction* end = cut.entry.getTerminator();
    llvm::IRBuilder<> at_entry(end);
    at_entry.SetCurrentDebugLocation(cut.question.call->getDebugLoc());
    llvm::Value* left =
        at_entry.CreateLoad(cut.budget.getAllocatedType(), &cut.budget, "left");
    llvm::Value* turns = at_entry.CreateZExtOrTrunc(
        at_entry.CreateLShr(left, llvm::Log2_64_Ceil(cut.units)), start.getType());
    // If this overflows, the exact computation below gets it right.
    llvm::Value* reached = counted.is_up ? at_entry.CreateAdd(&start, turns)
                                         : at_entry.CreateSub(&start, turns);
    llvm::Value* is_near = at_entry.CreateICmp(counted.test->getPredicate(), reached,
                                               counted.limit, "is.near");
    llvm::Instruction* near_end = llvm::SplitBlockAndInsertIfThen(
        is_near, end->getIterator(), false,
        llvm::MDBuilder(end->getContext()).createUnlikelyBranchWeights());
    llvm::IRBuilder<> at_near(near_end);
    llvm::Value* nearer = nearer_limit(at_near, counted, start, *turns);

    auto* stop = llvm::PHINode::Create(start.getType(), 2, "stop",
                                       end->getParent()->begin());
    stop->addIncoming(counted.limit, &cut.entry);
    stop->addIncoming(nearer, near_end->getParent());
    return stop;
}

/// @brief Gives a counted loop a nearer limit; its turns stay as they were.
///
///     entry: stop = limit
///            if start + left < limit      // rare, so out of the way
///                stop = min(limit, start + left), without overflow
///     head:  if count < stop goto body
///     leave: left -= count - start        // not below 0
///            if count < limit goto ask else goto exit
/// @param cut The loop.
/// @param counted Its test.
void limit_count(const Cut& cut, const CountedTest& counted)
{
    llvm::Type* left_ty = cut.budget.getAllocatedType();
    llvm::PHINode* count = counted.count;
    llvm::Value* start = count->getIncomingValueForBlock(&cut.entry);
    const auto past = counted.test->getPredicate();
    llvm::BranchInst* branch = test_in_head(cut.question, cut.loop);
    const auto [leave, exit] = split_exit(*cut.question.head, *branch);
    counted.test->setOperand(1, limit_at_entry(cut, counted, *start));

    llvm::IRBuilder<> at_leave(leave);
    at_leave.SetCurrentDebugLocation(branch->getDebugLoc());
    llvm::Value* turns = counted.is_up ? at_leave.CreateSub(count, start)
                                       : at_leave.CreateSub(start, count);
    llvm::Value* used = at_leave.CreateShl(at_leave.CreateZExtOrTrunc(turns, left_ty),
                                           llvm::Log2_64_Ceil(cut.units));
    // Loaded again: inner loops have used up some of it, or asked and reset it. After
    // that this loop's own turns can be more than what is left.
    llvm::Value* left = at_leave.CreateLoad(left_ty, &cut.budget, "left");
    left = cut.loop.isInnermost()
               ? at_leave.CreateSub(left, used)
               : at_leave.CreateBinaryIntrinsic(llvm::Intrinsic::usub_sat, left, used);
    at_leave.CreateStore(left, &cut.budget);
    at_leave.CreateCondBr(at_leave.CreateICmp(past, count, counted.limit), &cut.ask,
                          exit);
}

/// @brief Counts the turns of any other loop.
///
/// The loop's own test moves up into the head when nothing speaks against it. The
/// stretch then has a single exit, and LLVM can vectorize it.
/// @param cut The loop.
/// @param has_test Whether the turn begins with a test that may move, see only_tests().
void count_turns(const Cut& cut, bool has_test)
{
    llvm::Type* left_ty = cut.budget.getAllocatedType();
    llvm::BasicBlock& head = *cut.question.head;
    llvm::IRBuilder<> at_head(&head);
    at_head.SetCurrentDebugLocation(cut.question.call->getDebugLoc());
    llvm::Value* left = at_head.CreateLoad(left_ty, &cut.budget, "left");
    llvm::Value* cost = llvm::ConstantInt::get(left_ty, cut.units);
    llvm::Value* within = at_head.CreateICmpUGE(left, cost, "within");
    at_head.CreateStore(at_head.CreateSub(left, cost), &cut.budget);
    if (!has_test) {
        at_head.CreateCondBr(within, cut.question.turn, &cut.ask);
        return;
    }
    llvm::BranchInst* test = test_in_head(cut.question, cut.loop);
    const auto [leave, exit] = split_exit(head, *test);
    test->setCondition(
        llvm::IRBuilder<>(test).CreateAnd(test->getCondition(), within));
    llvm::IRBuilder<> at_leave(leave);
    at_leave.SetCurrentDebugLocation(test->getDebugLoc());
    at_leave.CreateCondBr(within, exit, &cut.ask);
}

} // namespace

YieldPoint limit_loop(llvm::Loop& loop, const LoopQuestion& question,
                      std::uint64_t units, llvm::AllocaInst& budget)
{
    llvm::BasicBlock& head = *question.head;
    const bool has_test = only_tests(*question.turn, loop);
    const auto counted =
        has_test ? find_counted_test(question, loop) : std::nullopt;

    llvm::BasicBlock* before = loop.getLoopPreheader();
    llvm::BasicBlock* entry = llvm::SplitEdge(before, &head);
    entry->setName("for.entry");
    auto* ask = llvm::BasicBlock::Create(head.getContext(), "for.ask",
                                         head.getParent(), question.yield);
    remove_branch(question);
    question.call->moveBefore(*ask, ask->end());
    question.yield->replacePhiUsesWith(&head, ask);
    llvm::IRBuilder<> at_ask(ask);
    at_ask.SetCurrentDebugLocation(question.call->getDebugLoc());
    at_ask.CreateStore(
        llvm::ConstantInt::get(budget.getAllocatedType(), kTurnBudget), &budget);
    at_ask.CreateCondBr(
        at_ask.CreateIsNotNull(question.call), question.yield, entry,
        llvm::MDBuilder(head.getContext()).createUnlikelyBranchWeights());
    go_on_at(question, *before, *entry, *ask);

    const Cut cut{.question = question, .loop = loop, .entry = *entry, .ask = *ask,
                  .budget = budget, .units = units};
    // Rounding the units of a turn up to a power of two must leave some turns.
    if (counted && units <= kTurnBudget / 64)
        limit_count(cut, *counted);
    else
        count_turns(cut, has_test);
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
