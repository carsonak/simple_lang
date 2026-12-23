/// @file
/// @brief Follows the addresses of temporaries.

#include "coroutine_temporaries.hpp"

#include <llvm/IR/CFG.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/DataLayout.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/IntrinsicInst.h>

#include <algorithm>
#include <iterator>
#include <set>
#include <vector>

namespace slang::codegen {

namespace {

/// @brief Whether a value of this type may have an address in it.
bool may_have_address(const llvm::Type* type)
{
    return type->isPointerTy() ||
           std::ranges::any_of(type->subtypes(), [](const llvm::Type* part) {
               return may_have_address(part);
           });
}

/// @brief Whether a call may leave an address with somebody who uses it after the call.
bool may_keep_argument(const llvm::CallBase& call)
{
    if (llvm::isa<llvm::IntrinsicInst>(call))
        return false;
    const llvm::Function* const callee = call.getCalledFunction();
    // The runtime keeps only what an operation needs that has begun and not ended.
    return callee == nullptr || !callee->getName().starts_with("slang_rt_") ||
           callee->getName().ends_with("_start") || may_have_address(call.getType());
}

/// @brief Whether the function can stop after @p from, before @p slot gets a new value.
///        The last stop does not count: nothing is used after it.
bool can_stop_after(const llvm::Instruction& from, const llvm::AllocaInst& slot)
{
    enum class Found { Nothing, NewValue, Stop };
    const auto look = [&](llvm::BasicBlock::const_iterator at,
                          const llvm::BasicBlock& block) {
        for (; at != block.end(); ++at) {
            if (const auto* call = llvm::dyn_cast<llvm::IntrinsicInst>(&*at);
                call != nullptr &&
                call->getIntrinsicID() == llvm::Intrinsic::coro_suspend &&
                !llvm::cast<llvm::ConstantInt>(call->getArgOperand(1))->isOne())
                return Found::Stop;
            if (const auto* store = llvm::dyn_cast<llvm::StoreInst>(&*at);
                store != nullptr && store->getPointerOperand() == &slot &&
                store->getValueOperand()->getType() == slot.getAllocatedType())
                return Found::NewValue;
        }
        return Found::Nothing;
    };
    std::vector<const llvm::BasicBlock*> open;
    std::set<const llvm::BasicBlock*> seen;
    const auto go_on_after = [&](const llvm::BasicBlock& block) {
        for (const llvm::BasicBlock* next : llvm::successors(&block))
            if (seen.insert(next).second)
                open.push_back(next);
    };
    const auto visit = [&](llvm::BasicBlock::const_iterator at,
                           const llvm::BasicBlock& block) {
        const Found found = look(at, block);
        if (found == Found::Nothing)
            go_on_after(block);
        return found == Found::Stop;
    };
    if (visit(std::next(from.getIterator()), *from.getParent()))
        return true;
    while (!open.empty()) {
        const llvm::BasicBlock& block = *open.back();
        open.pop_back();
        if (visit(block.begin(), block))
            return true;
    }
    return false;
}

/// @brief The instructions that give the address of a slot, or of a part of it, away.
/// @param has_mark Set when the life time of the slot is marked already.
std::vector<const llvm::Instruction*> places_that_lend(const llvm::AllocaInst& slot,
                                                       bool& has_mark)
{
    std::vector<const llvm::Instruction*> places;
    std::vector<const llvm::Value*> addresses{&slot};
    std::set<const llvm::Value*> seen;
    while (!addresses.empty()) {
        const llvm::Value* const address = addresses.back();
        addresses.pop_back();
        if (!seen.insert(address).second)
            continue;
        for (const llvm::User* user : address->users()) {
            const auto* const at = llvm::dyn_cast<llvm::Instruction>(user);
            if (at == nullptr)
                continue;
            if (const auto* store = llvm::dyn_cast<llvm::StoreInst>(at)) {
                if (store->getValueOperand() == address)
                    places.push_back(store);
            } else if (const auto* call = llvm::dyn_cast<llvm::CallBase>(at)) {
                has_mark = has_mark || call->isLifetimeStartOrEnd();
                if (may_keep_argument(*call))
                    places.push_back(call);
            } else if (!llvm::isa<llvm::LoadInst, llvm::CmpInst>(at)) {
                // Another address, a cast, or a value such as a slice that has it inside.
                addresses.push_back(at);
            }
        }
    }
    return places;
}

/// @brief Finds the slots that others may read while the coroutine is stopped.
/// @param coroutine See keep_lent_temporaries().
/// @param header See keep_lent_temporaries().
/// @return Slots whose life time is not marked yet.
std::vector<llvm::AllocaInst*> slots_lent_across_stops(llvm::Function& coroutine,
                                                       const llvm::AllocaInst& header)
{
    std::vector<llvm::AllocaInst*> lent;
    for (llvm::Instruction& instruction : coroutine.getEntryBlock()) {
        auto* const slot = llvm::dyn_cast<llvm::AllocaInst>(&instruction);
        // Nobody reads a slot without a size, and AddressSanitizer cannot mark one.
        if (slot == nullptr || slot == &header ||
            coroutine.getDataLayout().getTypeAllocSize(slot->getAllocatedType()).isZero())
            continue;
        bool has_mark = false;
        const auto places = places_that_lend(*slot, has_mark);
        if (!has_mark && std::ranges::any_of(places, [&](const llvm::Instruction* at) {
                return can_stop_after(*at, *slot);
            }))
            lent.push_back(slot);
    }
    return lent;
}

} // namespace

void keep_lent_temporaries(llvm::Function& coroutine, llvm::Instruction& handle,
                           llvm::BasicBlock& end, const llvm::AllocaInst& header)
{
    llvm::IRBuilder<> at_begin(handle.getParent(), std::next(handle.getIterator()));
    llvm::IRBuilder<> at_end(&end, end.getFirstInsertionPt());
    const llvm::DataLayout& layout = coroutine.getDataLayout();
    for (llvm::AllocaInst* const slot : slots_lent_across_stops(coroutine, header)) {
        llvm::ConstantInt* const size = at_begin.getInt64(
            layout.getTypeAllocSize(slot->getAllocatedType()).getFixedValue());
        at_begin.CreateLifetimeStart(slot, size);
        at_end.CreateLifetimeEnd(slot, size);
    }
}

} // namespace slang::codegen
