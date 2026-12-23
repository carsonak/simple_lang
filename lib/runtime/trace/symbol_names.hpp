/// @file
/// @brief What the names of symbols say about the source.
#ifndef SLANG_RUNTIME_TRACE_SYMBOL_NAMES_HPP
#define SLANG_RUNTIME_TRACE_SYMBOL_NAMES_HPP

#include <string>
#include <string_view>

namespace slang::rt {

/// @brief Turns a symbol name into the spelling of the source.
///
/// `_.area` is `area` of the program's own module; `Pair__i64__str.fmt` is `Pair![i64, str].fmt`;
/// `_xx` in a type argument is the character with hex code `xx`.
/// @param symbol Name as linked.
/// @return Name as written in the program.
[[nodiscard]] std::string source_name(std::string_view symbol);

/// @brief Tells whether a symbol belongs to the runtime or the C library, whose frames are not part
///        of the program's calls.
/// @param name Symbol name.
/// @return `true` for them.
[[nodiscard]] bool is_runtime_symbol(std::string_view name);

} // namespace slang::rt

#endif // SLANG_RUNTIME_TRACE_SYMBOL_NAMES_HPP
