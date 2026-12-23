/// @file
/// @brief What the emitter keeps about open scopes: where jumps out of them lead, and the work owed
///        before.

#ifndef SLANG_LIB_CODEGEN_SCOPE_EXITS_HPP
#define SLANG_LIB_CODEGEN_SCOPE_EXITS_HPP

#include "slang/hir/fwd.hpp"
#include "slang/hir/statements.hpp"
#include "slang/hir/types.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/IR/Instructions.h>

#include <cstddef>
#include <string>

namespace slang::codegen {

using namespace slang::hir;

/// @brief Where jumps out of a loop or a labelled block lead.
struct ControlTarget {
  std::string label;                       ///< Label, or empty.
  bool is_loop = false;                    ///< `break` and `continue` may target it.
  llvm::BasicBlock* break_bb = nullptr;    ///< Where `break` goes.
  llvm::BasicBlock* continue_bb = nullptr; ///< Where `continue` goes.
  llvm::BasicBlock* yield_bb = nullptr;    ///< Where `yield` goes.
  llvm::AllocaInst* result_slot = nullptr; ///< Takes the yielded value, if any.
  llvm::Type* result_ty = nullptr;         ///< Type of that value.
  std::size_t cleanup_depth = 0;           ///< Cleanups that outlive a jump here.
};

/// @brief Work owed when control leaves the scope that registered it.
///
/// Cleanups form a stack. Falling out of a scope runs and removes its entries; `return`, `?`,
/// `break`, `continue`, and `yield` emit copies of all entries above their target and leave the
/// stack unchanged.
struct Cleanup {
  /// @brief What the entry does.
  enum class Kind {
    Drop,          ///< Destroy the value at `ptr`.
    RestoreRegion, ///< Make the region in `ptr` the active one again.
    ResetRegion,   ///< Empty the region in `ptr`, keeping its memory.
    Finally,       ///< Run the `finally` block of `loop`.
  };
  Kind kind = Kind::Drop;           ///< What to do.
  bool is_temporary = false;        ///< Ends with its statement, not its block.
  TypeId type = kInvalidTypeId;     ///< Type destroyed by `Drop`.
  llvm::Value* ptr = nullptr;       ///< Slot that holds the value or region.
  llvm::Value* region = nullptr;    ///< Slot of the region a `RestoreRegion` leaves.
  llvm::AllocaInst* flag = nullptr; ///< `i1` set while the value is owned; `nullptr` = always.
  const HirFor* loop = nullptr;     ///< Loop of a `Finally` entry.
  std::size_t control_depth = 0;    ///< Control targets outside `loop`.
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_SCOPE_EXITS_HPP
