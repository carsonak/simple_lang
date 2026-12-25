/// @file
/// @brief Entry points of semantic analysis.

#include "slang/sema/sema.hpp"

#include "module_analyzer.hpp"

#include "slang/ast/declarations.hpp"
#include "slang/hir/module.hpp"
#include "slang/support/logger.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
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

hir::HirModule SemanticAnalyzer::analyze_with_imports(
    std::string_view module_name, std::span<const ast::Program* const> programs,
    std::span<const ImportedModule> imports, std::span<const std::string> names_elsewhere) {
  diag::DiagnosticEngine generic_diag;
  ZeroNeeds zero_needs =
      ModuleAnalyzer(module_name, generic_diag, nullptr, target_).check_generics(programs, imports);
  diag::DiagnosticEngine found;
  for (const auto& d : diag_.diagnostics())
    found.report(d);
  const std::size_t known = found.diagnostics().size();
  hir::HirModule module = ModuleAnalyzer(module_name, found, logger_, target_)
                              .run(programs, imports, names_elsewhere, std::move(zero_needs));

  // An instance may report the same mistake. The report from the generic code itself speaks of `T`,
  // which its author wrote, so it is the one to show.
  using Place = std::pair<std::uint32_t, std::size_t>;
  const auto place_of = [](const diag::Diagnostic& d) {
    return Place{d.span.start.file, d.span.start.offset};
  };
  std::map<Place, const diag::Diagnostic*> in_generics;
  for (const auto& d : generic_diag.diagnostics())
    in_generics.emplace(place_of(d), &d);
  std::set<Place> seen;
  for (const auto& d : std::span(found.diagnostics()).subspan(known)) {
    const auto same = in_generics.find(place_of(d));
    diag_.report(same != in_generics.end() && same->second->code == d.code ? *same->second : d);
  }
  for (const auto& d : diag_.diagnostics())
    seen.insert(place_of(d));
  for (const auto& d : generic_diag.diagnostics()) {
    if (seen.insert(place_of(d)).second)
      diag_.report(d);
  }
  return module;
}

} // namespace slang::sema
