/// @file
/// @brief Prelude type name recognition for `std.core`.

#ifndef SLANG_AST_PRELUDE_HPP
#define SLANG_AST_PRELUDE_HPP

#include <string_view>

namespace slang::ast {

/// @brief Tells whether a name of `std.core` is known without an import.
/// @param name Name of a type.
/// @return `true` for `Option`, `Result`, `Ordering`, `FmtBuf`, and `String`.
[[nodiscard]] constexpr bool is_prelude_name(std::string_view name) {
  return name == "Option" || name == "Result" || name == "Ordering" || name == "FmtBuf" ||
         name == "String";
}

} // namespace slang::ast

#endif // SLANG_AST_PRELUDE_HPP
