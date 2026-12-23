/// @file
/// @brief Keeps temporary values where a waiting function can still read them.
///
/// `first(["one", "two"])` lends `first` a slice of an array that has no name. When `first` stops,
/// so does its caller, and the stack that both ran on goes to others. LLVM moves a variable from
/// the stack into the frame of a coroutine only when the coroutine itself uses it before and after
/// a stop; it does not see that somebody else has its address.
///
/// Named variables are marked as alive in the whole function, see TaskEmitter. For the temporaries
/// that would make every frame large, so only those are marked whose address has been given away
/// when the function may stop.
#ifndef SLANG_LIB_CODEGEN_COROUTINE_TEMPORARIES_HPP
#define SLANG_LIB_CODEGEN_COROUTINE_TEMPORARIES_HPP

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Instructions.h>

namespace slang::codegen {

/// @brief Makes LLVM keep in the frame what others may read while the coroutine is stopped.
///
/// LLVM looks for a use after a stop, so each such slot gets two marks of its life time: one before
/// everything and one, the use, where the function ends.
/// @param coroutine Function with all its blocks, before LLVM splits it.
/// @param handle Result of `llvm.coro.begin`; the slots live from there.
/// @param end Block that every way out of the function goes through.
/// @param header Slot that is used after @p end and must not get a mark.
void keep_lent_temporaries(llvm::Function& coroutine, llvm::Instruction& handle,
                           llvm::BasicBlock& end, const llvm::AllocaInst& header);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_COROUTINE_TEMPORARIES_HPP
