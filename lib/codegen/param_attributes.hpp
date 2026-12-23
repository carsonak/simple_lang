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

/// @brief Says how a C function gets and returns integers smaller than 32 bits.
///
/// C code compiled by Clang expects them widened to 32 bits, by zeros or by the sign. Without this
/// LLVM leaves the upper bits of the register as they were.
/// @param lfn Declaration of the C function.
/// @param fn Its HIR function.
/// @param is_signed Tells for an integer type whether it is widened by its sign.
void add_c_extensions(llvm::Function& lfn, const hir::HirFunction& fn,
                      const std::function<bool(hir::TypeId)>& is_signed);

} // namespace slang::codegen

#endif // SLANG_CODEGEN_PARAM_ATTRIBUTES_HPP
