/// @file
/// @brief Two-pass semantic analyzer: Pass 1 symbol indexer and Pass 2 Typed HIR lowering.

#ifndef SLANG_SEMA_SEMA_HPP
#define SLANG_SEMA_SEMA_HPP

#include "slang/ast/fwd.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/fwd.hpp"
#include "slang/support/target_features.hpp"

#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace slang::support {
class Logger;
} // namespace slang::support

/// @brief Name resolution, type checking, monomorphization, ownership, region, and HIR lowering.
namespace slang::sema {

/// @brief Cached body-derived semantic effects for one non-generic foreign function.
struct ForeignFnSummary {
  bool allocates = false;           ///< Receives implicit active `Region*`.
  bool is_suspending = false;       ///< May suspend its coroutine.
  bool waits = false;               ///< Waits on some path, not only in unknown functions.
  bool has_loop = false;            ///< The body has a `for`.
  bool hides_region = false;        ///< Return value may hide a region allocation.
  bool hides_one_coroutine = false; ///< Return value may hide a single-coroutine value.
  bool hides_destructor = false;    ///< Return value may hide a destructor that uses references.
  /// Bit `i` is set when pointer parameter `i` is proven never to escape the call.
  std::uint64_t no_capture_params = 0;
};

/// @brief Parsed AST files of an imported module.
struct ImportedModule {
  std::string canonical_name; ///< Full dot-separated module name (e.g. `"app.math"`).
  std::vector<const ast::Program*> programs; ///< Parsed AST programs of the imported module.
  /// Names written in the module's `*_test.sl` files when they are not compiled, so that what only
  /// tests use does not count as unused.
  std::vector<std::string> test_names;
  bool is_foreign = false; ///< `true` for `std` and external packages (not `slangc test std`).
  bool need_bodies =
      true; ///< `false` to skip lowering/checking concrete bodies using `cached_summary`.
  /// Optional cached summary for non-generic functions of this foreign module.
  const std::unordered_map<std::string, ForeignFnSummary>* cached_summary = nullptr;
};

/// @brief Two-pass frontend analyzer turning one or more parsed AST Programs (all `.sl` files in a
///        module) into a verified Typed hir::HirModule.
class SemanticAnalyzer {
public:
  /// @brief Constructs a semantic analyzer bound to a diagnostic engine and optional logger.
  /// @param diag Diagnostic engine receiving `S0001..` semantic diagnostics.
  /// @param logger Optional logger for `Sema` and `Hir` phase timings and traces.
  /// @param target Target architecture and compile-time enabled CPU features.
  explicit SemanticAnalyzer(
      diag::DiagnosticEngine& diag, support::Logger* logger = nullptr,
      support::TargetInfo target = support::default_host_target_info()) noexcept;

  /// @brief Analyzes a single-file Program into a Typed HirModule.
  /// @param module_name Canonical module name.
  /// @param program Parsed AST Program.
  /// @return Lowered Typed HirModule (check `diag.has_errors()` for validity).
  [[nodiscard]] hir::HirModule analyze(std::string_view module_name, const ast::Program& program);

  /// @brief Analyzes a multi-file module (Directory = Module) with order-independent Pass 1
  /// indexing.
  /// @param module_name Canonical module name.
  /// @param programs All parsed AST Programs belonging to this module.
  /// @return Lowered Typed HirModule.
  [[nodiscard]] hir::HirModule analyze_module(std::string_view module_name,
                                              std::span<const ast::Program* const> programs);

  /// @brief Analyzes a multi-file module together with resolved imported modules.
  /// @param module_name Canonical module name.
  /// @param programs All parsed AST Programs belonging to this module.
  /// @param imports Resolved imported modules visible via their local alias or canonical name.
  /// @param names_elsewhere Names, in order, that other programs of the folder or its tests write:
  ///        what only they use is not reported as unused.
  /// @return Lowered Typed HirModule.
  [[nodiscard]] hir::HirModule
  analyze_with_imports(std::string_view module_name, std::span<const ast::Program* const> programs,
                       std::span<const ImportedModule> imports,
                       std::span<const std::string> names_elsewhere = {});

private:
  diag::DiagnosticEngine& diag_;
  support::Logger* logger_;
  support::TargetInfo target_;
};

} // namespace slang::sema

#endif // SLANG_SEMA_SEMA_HPP
