/// @file
/// @brief Checks that every value handed over has the type its receiver needs.

#ifndef SLANG_SEMA_TYPE_CHECK_HPP
#define SLANG_SEMA_TYPE_CHECK_HPP

#include <functional>

#include "slang/diag/diagnostic.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"

namespace slang::sema {

/// @brief Decides whether a value of the first type can be used as the second.
using TypeCompatibility = std::function<bool(hir::TypeId, hir::TypeId)>;

/// @brief Reports mismatched types in the finished HIR of @p mod (`S0010`).
///
/// Covers returned and yielded values, assignments, sent values, arguments,
/// conditions, and the members of literals. Lowering already applied implicit
/// conversions, so what still differs here is an error in the program.
/// @param mod Module to check.
/// @param compatible Conversions that codegen performs by itself.
/// @param diag Sink for errors; each one is reported once.
void check_types(const hir::HirModule& mod, const TypeCompatibility& compatible,
                 diag::DiagnosticEngine& diag);

} // namespace slang::sema

#endif // SLANG_SEMA_TYPE_CHECK_HPP
