/// @file
/// @brief Finds the names of a module that nothing uses.

#ifndef SLANG_LIB_SEMA_UNUSED_NAMES_HPP
#define SLANG_LIB_SEMA_UNUSED_NAMES_HPP

#include "module_analyzer.hpp"

#include <span>

namespace slang::sema {

/// @brief Reports private functions, methods, types and constants that nothing in their module
///        names (`W0006`, `W0007`), and parameters that a private function never reads (`W0008`).
class UnusedNames {
public:
  /// @brief Prepares the use in one analysis.
  /// @param analyzer The analysis.
  explicit UnusedNames(ModuleAnalyzer& analyzer) : sema_(analyzer) {}

  /// @brief Notes the parameters that a function never reads.
  /// @param decl The function as written.
  /// @param fn The function being lowered, whose parameters are declared.
  /// @note Functions whose signature something else fixes are left out:
  ///       `pub` ones, `extern` ones, operators, and methods that an
  ///       interface or the language calls. The notes are reported by
  ///       report(), unless the function is used as a value.
  void note_params(const ast::FunDecl& decl, const HirFunction& fn);

  /// @brief Reports what nothing uses, once every body is lowered.
  /// @param programs The files of the program itself.
  /// @param imports The modules it imports, each with its files.
  /// @param names_elsewhere Names, in order, that other files beside the program write.
  /// @note A name counts as used when it is written more often than it is declared, also by a test
  ///       file of the module.
  void report(std::span<const ast::Program* const> programs,
              std::span<const ImportedModule> imports,
              std::span<const std::string> names_elsewhere);

private:
  ModuleAnalyzer& sema_; ///< The analysis, whose state is read.
};

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_UNUSED_NAMES_HPP
