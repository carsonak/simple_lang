/// @file
/// @brief Analyzes programs given as text, for the tests of the semantic analysis.
#ifndef SLANG_TESTS_SEMA_ANALYZED_SOURCE_HPP
#define SLANG_TESTS_SEMA_ANALYZED_SOURCE_HPP

#include "core_module.hpp"

#include "slang/diag/codes.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/module.hpp"
#include "slang/parser/parser.hpp"
#include "slang/source/source_buffer.hpp"

#include <string>
#include <utility>

namespace slang::sema_tests {

using namespace slang::diag;
using namespace slang::hir;
using namespace slang::parser;
using namespace slang::source;

inline HirModule analyze_src(std::string src, DiagnosticEngine& diag) {
  SourceBuffer buf("sema_test.sl", std::move(src));
  Parser parser(buf, diag);
  auto parsed = parser.parse_program();
  return analyze_with_core("test_mod", parsed.program, diag);
}

/// @brief Analyzes a program that must be rejected.
/// @return Codes of its errors in order, separated by spaces.
inline std::string error_codes(const std::string& src) {
  DiagnosticEngine diag;
  (void)analyze_src(src, diag);
  std::string codes;
  for (const auto& d : diag.diagnostics())
    if (d.severity == slang::diag::DiagnosticSeverity::Error)
      codes += (codes.empty() ? "" : " ") + std::string(to_string(d.code));
  return codes;
}

/// @brief Wraps statements in a function without a return type.
inline std::string in_fun(const std::string& body) {
  return "fun f() { " + body + " }";
}

} // namespace slang::sema_tests

#endif // SLANG_TESTS_SEMA_ANALYZED_SOURCE_HPP
