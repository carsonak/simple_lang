/// @file
/// @brief What LLVM may assume about a function's pointer parameters.

#ifndef SLANG_CODEGEN_PARAM_ATTRIBUTES_HPP
#define SLANG_CODEGEN_PARAM_ATTRIBUTES_HPP

#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"

#include <llvm/IR/Function.h>

#include <functional>

namespace slang::codegen {

/// @brief Marks the pointer parameters of @p lfn with what the language promises about them.
/// @param lfn The LLVM function, declared with @p fn's parameters first.
/// @param fn Its HIR function; extern functions get nothing.
/// @param hir The module that owns @p fn's types.
/// @param lower Lowers a HIR type to its LLVM type.
/// @note A `*T` or `*mut T` is never null and leads to a whole, aligned `T`: `nonnull`,
///       `dereferenceable` and `align`. A `*mut T` is the only way to reach its target while the
///       call runs (rule `borrow.exclusive`, S0042), so it is also `noalias`. A `*T` whose target
///       holds no cell cannot change while the call runs: `noalias` and `readonly`. A `RawPtr`, an
///       interface pointer, or a pointer into a region gets nothing, since `@[unsafe]` code vouches
///       for those itself.
void add_param_attributes(llvm::Function& lfn, const hir::HirFunction& fn,
                          const hir::HirModule& hir,
                          const std::function<llvm::Type*(hir::TypeId)>& lower);

/// @brief Tells whether a value of @p id may be changed through a `*T` because it contains a cell.
/// @param hir The module that owns @p id.
/// @param id The type to inspect.
/// @return `true` when any part is a `@[cell]` struct or an unknown erased/generic type.
[[nodiscard]] bool type_holds_cell(const hir::HirModule& hir, hir::TypeId id);

/// @brief Records coroutine-parameter `noalias` and `readonly` bitmasks on @p coro_fn.
///
/// The coroutine copy shifts parameters by 1 (argument 0 is the result pointer). The masks are
/// consumed when outlining yield-free loop chunks and stripped once `CoroSplitPass` finishes.
/// @param coro_fn Presplit coroutine LLVM function.
/// @param fn Its HIR function.
/// @param hir The module that owns @p fn's types.
/// @param lower Lowers a HIR type to its LLVM type.
void mark_coro_alias_hints(llvm::Function& coro_fn, const hir::HirFunction& fn,
                           const hir::HirModule& hir,
                           const std::function<llvm::Type*(hir::TypeId)>& lower);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_PARAM_ATTRIBUTES_HPP
