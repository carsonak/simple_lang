/// @file
/// @brief How small integers travel to and from C functions.
///
/// c_signatures.hpp does the same for structs. The runtime's functions are C functions too.

#ifndef SLANG_LIB_CODEGEN_C_INTEGERS_HPP
#define SLANG_LIB_CODEGEN_C_INTEGERS_HPP

#include "slang/hir/expressions.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"

#include <llvm/IR/Attributes.h>

#include <functional>

// Documented where they are defined.
/// @cond
namespace llvm {
class CallInst;
class Function;
class Triple;
class Type;
} // namespace llvm

/// @endcond

namespace slang::codegen {

/// @brief Tells how C passes and returns an integer that does not fill its register.
///
/// Nearly everywhere values under 32 bits are widened to 32 by whoever gives them, by zeros or by
/// the sign, and on some 64-bit systems 32-bit values are widened to 64. The other side relies on
/// it, but LLVM leaves the upper bits as they were unless it is told. On 64-bit ARM, except from
/// Apple, nobody may rely on them.
/// @param triple The system, whose rules apply.
/// @param type Type of the parameter or result.
/// @param is_signed Whether the integer has a sign.
/// @return `SExt`, `ZExt`, or `None`, also for what is no integer.
[[nodiscard]] llvm::Attribute::AttrKind c_extension(const llvm::Triple& triple,
                                                    const llvm::Type* type, bool is_signed);

/// @brief Says how a C function gets and returns small integers, see c_extension().
/// @param lfn Declaration of the C function.
/// @param fn Its HIR function.
/// @param is_signed Tells for an integer type whether it has a sign.
void add_c_extensions(llvm::Function& lfn, const hir::HirFunction& fn,
                      const std::function<bool(hir::TypeId)>& is_signed);

/// @brief Marks the integers that a call gives to the `...` of a C function as the C compiler of
/// the
///        target would.
/// @param made The call.
/// @param call Where the arguments come from.
/// @param is_signed Tells whether a type is an integer with a sign.
void add_c_extensions(llvm::CallInst& made, const hir::HirCall& call,
                      const std::function<bool(hir::TypeId)>& is_signed);

} // namespace slang::codegen

#endif // SLANG_LIB_CODEGEN_C_INTEGERS_HPP
