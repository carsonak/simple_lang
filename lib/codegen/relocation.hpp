/// @file
/// @brief Region-escape relocation glue emission.

#ifndef SLANG_LIB_CODEGEN_RELOCATION_HPP
#define SLANG_LIB_CODEGEN_RELOCATION_HPP

#include "emitter_state.hpp"

#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"

#include <llvm/IR/BasicBlock.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Value.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang::codegen {

class IrEmitter;

/// @brief Region-escape relocation glue emission.
class Relocation {
public:
  /// @brief Constructs the emitter part.
  /// @param emitter Owning IR emitter.
  explicit Relocation(IrEmitter& emitter) : e_(emitter) {}

  /// @brief Returns how many region blocks of this function are open.
  /// @return Emitted value or status.
  [[nodiscard]] std::size_t open_region_count() const;

  /// @brief Copies what @p val owns out of the given regions into @p to.
  /// @param val Value being moved.
  /// @param type Its type.
  /// @param leaving Slots holding the regions it is moving out of.
  /// @param to Region that receives it, or null for the heap.
  /// @return The value, with its region memory replaced.
  llvm::Value* relocate_value(llvm::Value* val, TypeId type,
                              const std::vector<llvm::Value*>& leaving, llvm::Value* to);

  /// @brief Prepares a value carried by a jump out of region blocks.
  /// @param val Value being carried.
  /// @param type Its type.
  /// @param depth Cleanup depth of the jump's target.
  /// @return The value, safe to use after the regions have ended.
  llvm::Value* relocate_for_exit(llvm::Value* val, TypeId type, std::size_t depth);

  /// @brief Prepares a value assigned to a place that may outlive the region it was built in.
  ///
  /// A variable declared outside some region blocks gets the value in its own region. A place
  /// reached through a pointer or slice has an unknown lifetime, so the value goes to the heap,
  /// which outlives everything.
  /// @param val Value being stored.
  /// @param type Its type.
  /// @param target Place it is stored in.
  /// @return The value, safe to keep in @p target.
  llvm::Value* relocate_for_store(llvm::Value* val, TypeId type, const HirExpr& target);

  /// @brief Prepares a value that goes to another task, or to where another task may find it.
  ///
  /// Regions are not made for several threads, and nobody knows whether the task ends before them.
  /// So nothing of the value stays in any region, whichever function opened it. The same goes for
  /// what the task is lent as `*mut` and could make larger: it is moved to the heap where it is,
  /// which nobody else can see, as a `*mut` is the only way to its target.
  /// @param val Value being handed over.
  /// @param type Its type.
  /// @return The value, with all its memory on the heap.
  llvm::Value* relocate_for_other_task(llvm::Value* val, TypeId type);

  /// @brief Finds the outermost place where a callee may store its arguments.
  /// @param call The call.
  /// @param open How many region blocks are open.
  /// @return How many of them were open where that place was declared, @p open if there is no such
  ///         place, or nothing if the place is not known.
  [[nodiscard]] std::optional<std::size_t> outermost_place(const HirCall& call,
                                                           std::size_t open) const;

  /// @brief Finds the outermost place that values lead to.
  /// @param values The arguments of a call, or what a closure captures.
  /// @param open How many region blocks are open.
  /// @return As for the call.
  [[nodiscard]] std::optional<std::size_t>
  outermost_place(std::span<const std::unique_ptr<HirExpr>> values, std::size_t open) const;

  /// @brief Copies owned arguments out of this function's region blocks when the callee may store
  ///        them in a place that outlives a block.
  ///
  /// The callee's body is not looked at: any value it takes may end up in any place that it can
  /// reach through its arguments or, if it is a closure, through what it captured. A place lent
  /// with `x.&mut` keeps the region of `x`; any other gets the heap.
  /// @param call The call.
  /// @param vals Values of its arguments, replaced where memory moves.
  void relocate_call_args(const HirCall& call, std::vector<llvm::Value*>& vals);

  /// @brief Returns the number of region blocks open where the place's storage was declared, or
  ///        nothing when it is behind a pointer.
  /// @param target Input parameter.
  /// @return Emitted value or status.
  [[nodiscard]] std::optional<std::size_t> place_region_depth(const HirExpr& target) const;

  /// @brief Moves a value out of the region blocks opened after @p depth.
  /// @param val Value being moved.
  /// @param type Its type.
  /// @param depth Open blocks that outlive the destination; nothing means the destination may
  ///        outlive all of them, so it gets the heap.
  /// @return The value, with its memory in the destination's region.
  llvm::Value* relocate_out_of_open(llvm::Value* val, TypeId type,
                                    std::optional<std::size_t> depth);

  /// @brief Moves what the value at @p ptr owns out of the region @p from.
  /// @param ptr Input parameter.
  /// @param type Input parameter.
  /// @param from Input parameter.
  /// @param to Input parameter.
  void emit_relocate_at(llvm::Value* ptr, TypeId type, llvm::Value* from, llvm::Value* to);

  /// @brief Returns `void(ptr value, ptr from, ptr to)` relocating an aggregate or container.
  /// @param type Input parameter.
  /// @return Emitted value or status.
  llvm::Function* relocate_glue(TypeId type);

  /// @brief Emits the body of relocate_glue() for @p type at @p ptr.
  /// @param type Input parameter.
  /// @param ptr Input parameter.
  /// @param from Input parameter.
  /// @param to Input parameter.
  void emit_relocate_members(TypeId type, llvm::Value* ptr, llvm::Value* from, llvm::Value* to);

  /// @brief Returns `void(ptr value, ptr from)`, which moves everything to the heap that a value
  ///        lends as `*mut`, see type_lends_owners().
  /// @param type Type of the value.
  /// @return The function, made once for each type.
  llvm::Function* relocate_lent_glue(TypeId type);

  /// @brief Emits the body of relocate_lent_glue().
  /// @param type Type of the value.
  /// @param ptr Its address.
  /// @param from Region that is left.
  void emit_relocate_lent(TypeId type, llvm::Value* ptr, llvm::Value* from);

  /// @brief Moves what is at the end of a `*mut` to the heap, and what that lends in turn.
  /// @param type Type of the target.
  /// @param at Its address.
  /// @param from Region that is left.
  void relocate_target(TypeId type, llvm::Value* at, llvm::Value* from);

  /// @brief Emits `r.alloc(value)`: moves the value into the active region and has the region
  ///        destroy it when it ends.
  /// @param call Call of `$slang_region_alloc` with `r` and the value.
  /// @return Pointer to the value in the region.
  llvm::Value* emit_region_alloc(const HirCall& call);

private:
  IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_RELOCATION_HPP
