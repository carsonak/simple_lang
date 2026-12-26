/// @file
/// @brief Function, method, closure, and interface call emission.

#ifndef SLANG_LIB_CODEGEN_CALLS_HPP
#define SLANG_LIB_CODEGEN_CALLS_HPP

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

/// @brief Function, method, closure, and interface call emission.
class CallEmitter {
public:
  /// @brief Constructs the emitter part.
  /// @param emitter Owning IR emitter.
  explicit CallEmitter(IrEmitter& emitter) : e_(emitter) {}

  /// @brief `emit_call`.
  /// @param call Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_call(const HirCall& call, TypeId res_ty);

  /// @brief Emits the builtins that make, move, or destroy owned values, and those of regions,
  ///        channels, and tasks.
  /// @return Nothing when @p call is none of them.
  /// @param call Input parameter.
  /// @param res_ty Input parameter.
  std::optional<llvm::Value*> emit_ownership_builtin(const HirCall& call, TypeId res_ty);

  /// @brief Emits the builtins that look into slices, strings, and raw memory.
  /// @return Nothing when @p call is none of them.
  /// @param call Input parameter.
  /// @param res_ty Input parameter.
  std::optional<llvm::Value*> emit_memory_builtin(const HirCall& call, TypeId res_ty);

  /// @brief Emits the static functions and methods of `bigrat` and `bigfloat`.
  /// @return Nothing when @p call is none of them.
  /// @param call Input parameter.
  std::optional<llvm::Value*> emit_big_builtin(const HirCall& call);

  /// @brief Emits `slice.split_at(n)`, which stops the program when the slice is shorter
  /// (`RT0011`).
  /// @param call The slice, and the length of the first part.
  /// @param parts Type of the tuple with both.
  /// @return The tuple.
  llvm::Value* emit_split(const HirCall& call, TypeId parts);

  /// @brief Calls a function value.
  /// @param fn_val Function value `{ code, environment }`.
  /// @param args Arguments, ending with the active region.
  /// @param ret Return type.
  /// @return Result of the call.
  llvm::Value* emit_indirect_call(llvm::Value* fn_val, const std::vector<llvm::Value*>& args,
                                  TypeId ret);

  /// @brief Returns the region a call hands to its callee.
  /// @return The `@(region: r)` argument, or the current region for a constructor, otherwise null:
  ///         a callee never inherits a region, and a coroutine may outlive the one its spawner is
  ///         in.
  /// @param call Input parameter.
  llvm::Value* emit_region_argument(const HirCall& call);

  /// @brief Emits an atomic operation on a value of 1 to 8 bytes.
  /// @param name Input parameter.
  /// @param args Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_atomic(std::string_view name, const std::vector<llvm::Value*>& args,
                           TypeId res_ty);
  /// @brief `emit_intrinsic_call`.
  /// @param iname Input parameter.
  /// @param args Input parameter.
  /// @param res_ty Input parameter.
  /// @return Emitted value or status.
  llvm::Value* emit_intrinsic_call(std::string_view iname, const std::vector<llvm::Value*>& args,
                                   TypeId res_ty);

private:
  /// @brief Inlines an `@[inline]` suspending wrapper directly into the active coroutine caller.
  ///
  /// Lets fast-path wrappers (such as `Mutex.lock`) check an uncontended atomic path directly in
  /// the caller with zero child coroutine frame allocation or worker-loop bounce, while keeping
  /// full suspension and cancellation cleanup on the slow branch.
  /// @param callee Concrete `@[inline]` suspending HIR function.
  /// @param args Already-evaluated argument values matching `callee.params`.
  /// @param res_ty Result type of the call.
  /// @return Loaded call result, or `nullptr` for `()`.
  llvm::Value* emit_inline_coro_call(const HirFunction& callee,
                                     const std::vector<llvm::Value*>& args, TypeId res_ty);

  IrEmitter& e_;
};

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_CALLS_HPP
