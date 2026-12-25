/// @file
/// @brief Zero-value synthesis and eligibility checks (`Type()` and uninitialized locals).

#ifndef SLANG_LIB_SEMA_ZERO_VALUES_HPP
#define SLANG_LIB_SEMA_ZERO_VALUES_HPP

#include "slang/hir/fwd.hpp"
#include "slang/hir/types.hpp"
#include "slang/source/source_buffer.hpp"

#include <memory>
#include <set>
#include <string>

namespace slang::sema {

class ModuleAnalyzer;

/// @brief Checks whether a type has a zero value and builds its HIR expression.
class ZeroValues {
public:
  /// @brief Constructs the zero-value helper.
  /// @param analyzer Owning module analyzer.
  explicit ZeroValues(ModuleAnalyzer& analyzer) : a_(analyzer) {}

  /// @brief Returns why @p ty has no zero value, or empty if it has one.
  /// @param ty Resolved type to inspect.
  /// @param open Receives the type parameters in @p ty whose zero value it takes, if given.
  /// @return Human-readable reason, or empty string when a zero value exists. Type parameters are
  ///         taken to have one.
  [[nodiscard]] std::string missing_zero(hir::TypeId ty,
                                         std::set<hir::TypeId>* open = nullptr) const;

  /// @brief Returns whether @p ty's zero value needs runtime construction code.
  /// @param ty Resolved type to inspect.
  /// @return `true` if zeroing requires code beyond zero-filled bytes.
  [[nodiscard]] bool zero_takes_code(hir::TypeId ty) const;

  /// @brief Builds the zero value of @p ty, assuming `missing_zero(ty)` is empty.
  /// @param ty Resolved type to construct.
  /// @param span Source span for generated HIR nodes.
  /// @return Lowered zero-value expression.
  std::unique_ptr<hir::HirExpr> build_zero(hir::TypeId ty, source::SourceSpan span);

  /// @brief Checks and builds the zero value of @p ty, reporting `S0020` if none exists.
  /// @param ty Resolved type to construct.
  /// @param span Source span for diagnostics and generated HIR nodes.
  /// @return Lowered zero-value expression, or an error expression.
  std::unique_ptr<hir::HirExpr> zero_value(hir::TypeId ty, source::SourceSpan span);

private:
  /// @brief Returns why `new` of a struct cannot run without arguments.
  /// @param ctor Its canonical name.
  /// @param type_name Name of the struct, for the reason.
  /// @param open As in `missing_zero`.
  /// @return The reason, or empty.
  [[nodiscard]] std::string missing_for_new(const std::string& ctor, const std::string& type_name,
                                            std::set<hir::TypeId>* open) const;

  ModuleAnalyzer& a_;
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_ZERO_VALUES_HPP
