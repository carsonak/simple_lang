/// @file
/// @brief Human-readable Typed HIR dumper (`slangc dump hir`).

#ifndef SLANG_HIR_HIR_PRINTER_HPP
#define SLANG_HIR_HIR_PRINTER_HPP

#include "slang/hir/fwd.hpp"

#include <ostream>
#include <string>

namespace slang::hir {

/// @brief Writes a structured textual dump of @p module (types, flags, drops, expressions) to @p
/// out.
///
/// What the standard library declares is left out; instances of its generic types and functions are
/// shown.
/// @param module Typed HIR module to render.
/// @param out Destination output stream.
void print_hir(const HirModule& module, std::ostream& out);

/// @brief Formats @p module into a multi-line HIR string for `slangc dump hir` and tests.
/// @param module Typed HIR module to render.
/// @return Formatted HIR text.
[[nodiscard]] std::string format_hir(const HirModule& module);

} // namespace slang::hir

#endif // SLANG_HIR_HIR_PRINTER_HPP
