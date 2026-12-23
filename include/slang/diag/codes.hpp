/// @file
/// @brief The list of every diagnostic and trap code (`codes.def`) as C++.

#ifndef SLANG_DIAG_CODES_HPP
#define SLANG_DIAG_CODES_HPP

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace slang::diag {

/// @brief A code from `codes.def`. Reporting one that is not listed there does not compile.
enum class Code : std::uint8_t {
// Doxygen cannot read the list; docs/errors/ describes each code.
/// @cond
#define SLANG_CODE(code, kind, title) code,
#include "slang/diag/codes.def"
#undef SLANG_CODE
  /// @endcond
};

/// @brief Who reports a code, and what it does.
enum class CodeKind : std::uint8_t {
  Error,   ///< Found by the compiler, which then makes nothing.
  Warning, ///< Found by the compiler, which carries on.
  Trap,    ///< Stops a running program.
};

/// @brief One line of `codes.def`.
struct CodeInfo {
  Code code;              ///< The code.
  std::string_view name;  ///< How it is written, e.g. `S0041`.
  CodeKind kind;          ///< Who reports it.
  std::string_view title; ///< What it means, in a few words.
};

/// @brief Returns every code, in the order of `codes.def`.
/// @return One entry per code.
[[nodiscard]] std::span<const CodeInfo> all_codes() noexcept;

/// @brief Returns what is known about a code.
/// @param code Code to look up.
/// @return Its entry.
[[nodiscard]] const CodeInfo& info(Code code) noexcept;

/// @brief Returns how a code is written.
/// @param code Code to name.
/// @return Its name, e.g. `S0041`.
[[nodiscard]] std::string_view to_string(Code code) noexcept;

/// @brief Tells whether a code reports a name that is never used.
/// @param code Code to look up.
/// @return `true` for `W0001`, `W0002` and `W0006` to `W0008`, which `slangc build` treats as
///         errors.
[[nodiscard]] bool is_unused_code(Code code) noexcept;

/// @brief Finds a code by its name.
/// @param name For example `S0041`.
/// @return The code, or `std::nullopt` when there is none of that name.
[[nodiscard]] std::optional<Code> find_code(std::string_view name) noexcept;

/// @brief Returns the page of `docs/errors` about a code.
/// @param code Code to look up.
/// @return Markdown, or nothing when the code has no page.
[[nodiscard]] std::string_view error_page(Code code) noexcept;

/// @brief Prints the page about a code for reading in a terminal.
/// @param code Code to explain.
/// @param out Receives the text.
void explain(Code code, std::ostream& out);

/// @brief Prints the pages of error codes, as `slangc explain` does.
/// @param names Codes as the user wrote them; lower case is accepted.
/// @param out Receives the pages.
/// @param err Receives an error for each name that is no code.
/// @return 0, or 1 when a name is no code.
int explain_codes(std::span<const std::string> names, std::ostream& out, std::ostream& err);

} // namespace slang::diag

#endif // SLANG_DIAG_CODES_HPP
