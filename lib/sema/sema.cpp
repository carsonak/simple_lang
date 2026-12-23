/// @file
/// @brief Entry points of semantic analysis.

#include "slang/sema/sema.hpp"

#include "module_analyzer.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/hir/module.hpp"
#include "slang/support/logger.hpp"

#include <set>
#include <span>
#include <string_view>
#include <utility>

namespace slang::sema {

SemanticAnalyzer::SemanticAnalyzer(diag::DiagnosticEngine& diag, support::Logger* logger,
                                   support::TargetInfo target) noexcept
    : diag_(diag), logger_(logger), target_(std::move(target)) {}

hir::HirModule SemanticAnalyzer::analyze(std::string_view module_name,
                                         const ast::Program& program) {
  const ast::Program* ptr = &program;
  return analyze_module(module_name, std::span<const ast::Program* const>(&ptr, 1));
}

hir::HirModule SemanticAnalyzer::analyze_module(std::string_view module_name,
                                                std::span<const ast::Program* const> programs) {
  return analyze_with_imports(module_name, programs, {});
}

hir::HirModule SemanticAnalyzer::analyze_with_imports(std::string_view module_name,
                                                      std::span<const ast::Program* const> programs,
                                                      std::span<const ImportedModule> imports) {
  ModuleAnalyzer analyzer(module_name, diag_, logger_, target_);
  hir::HirModule module = analyzer.run(programs, imports);

  diag::DiagnosticEngine generic_diag;
  ModuleAnalyzer(module_name, generic_diag, nullptr, target_).check_generics(programs, imports);
  // An instance may already have reported the same place.
  std::set<std::pair<std::uint32_t, std::size_t>> seen;
  for (const auto& d : diag_.diagnostics())
    seen.emplace(d.span.start.file, d.span.start.offset);
  for (const auto& d : generic_diag.diagnostics()) {
    if (seen.emplace(d.span.start.file, d.span.start.offset).second)
      diag_.report(d);
  }
  return module;
}

} // namespace slang::sema
