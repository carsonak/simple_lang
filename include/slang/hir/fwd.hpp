/// @file
/// @brief Forward declarations and basic aliases for HIR node types.

#ifndef SLANG_HIR_FWD_HPP
#define SLANG_HIR_FWD_HPP

#include "slang/bigint/bigint.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <variant>

namespace slang::hir {

struct HirExpr;
struct HirStmt;
struct HirBlock;
struct HirLocal;
struct HirStructField;
struct HirStruct;
struct HirEnumVariant;
struct HirEnum;
struct HirInterfaceMethod;
struct HirInterface;
struct HirConst;
struct HirFunction;
struct HirModule;

/// @brief Compact local variable identifier within a single HirFunction.
using LocalId = std::uint32_t;

/// @brief Sentinel invalid LocalId value.
inline constexpr LocalId kInvalidLocalId = UINT32_MAX;

/// @brief Compile-time evaluated constant value stored on `const` declarations and folded literals.
using ConstValue = std::variant<std::monostate, BigInt, double, bool, std::uint32_t, std::string>;

} // namespace slang::hir

// Doxygen does not know the template of the standard library.
/// @cond
template <> struct std::default_delete<slang::hir::HirExpr> {
  void operator()(const slang::hir::HirExpr* p) const noexcept;
};

template <> struct std::default_delete<slang::hir::HirStmt> {
  void operator()(const slang::hir::HirStmt* p) const noexcept;
};

template <> struct std::default_delete<slang::hir::HirBlock> {
  void operator()(const slang::hir::HirBlock* p) const noexcept;
};

/// @endcond

#endif // SLANG_HIR_FWD_HPP
