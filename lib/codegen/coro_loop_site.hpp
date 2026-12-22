/// @file
/// @brief The places in a coroutine that the passes on its loops talk about.

#ifndef SLANG_LIB_CODEGEN_CORO_LOOP_SITE_HPP
#define SLANG_LIB_CODEGEN_CORO_LOOP_SITE_HPP

namespace llvm {
class BasicBlock;
class CallInst;
} // namespace llvm

namespace slang::codegen {

/// @brief The question at the head of a loop, as begin_loop_check() emits it.
///
/// `head` holds phis, the question and a branch, nothing else, and is the
/// header of the loop.
struct LoopQuestion {
    llvm::BasicBlock* head = nullptr;  ///< Header of the loop, where the question is.
    llvm::CallInst* call = nullptr;    ///< Call of `kShouldYieldFn`.
    llvm::BasicBlock* yield = nullptr; ///< Answer yes: stops the coroutine.
    llvm::BasicBlock* back = nullptr;  ///< Last block on the way from `yield` to `turn`.
    llvm::BasicBlock* turn = nullptr;  ///< Answer no: the turn of the loop.
};

/// @brief A place where a loop yields, after limit_loop() has moved it.
struct YieldPoint {
    llvm::BasicBlock* yield = nullptr; ///< Reached only to yield; not a hot path.
    llvm::BasicBlock* back = nullptr;  ///< Last block before the loop goes on.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CORO_LOOP_SITE_HPP
