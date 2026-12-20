/// @file
/// @brief The case in which each kind of name is written (design: "Names").

#ifndef SLANG_LIB_SEMA_NAME_CASE_HPP
#define SLANG_LIB_SEMA_NAME_CASE_HPP

#include "slang/ast/fwd.hpp"
#include "slang/source/source_buffer.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace slang::sema {

/// @brief How the words of a name are joined.
enum class NameCase : std::uint8_t {
    Pascal,     ///< Types, interfaces, variants, type parameters: `JsonValue`.
    Snake,      ///< Functions, variables, fields, modules: `read_line`.
    UpperSnake, ///< Constants of a module: `MAX_DEPTH`.
};

/// @brief Writes a name in a case, word by word.
///
/// Words are split at `_` and where a lower-case letter or digit is followed
/// by a capital, or a run of capitals by a capital and a lower-case letter. So
/// `JSONValue` and `json_value` both have the words `json` and `value`.
/// Leading and trailing underscores are kept.
/// @param name The name as written.
/// @param wanted The case to write it in.
/// @return The name in that case.
[[nodiscard]] std::string respell(std::string_view name, NameCase wanted);

/// @brief Names the case for a message.
/// @param c The case.
/// @return `PascalCase`, `snake_case` or `UPPER_SNAKE_CASE`.
[[nodiscard]] std::string_view to_string(NameCase c) noexcept;

/// @brief Receives a declared name that is not written in its case.
using CaseReport =
    std::function<void(std::string_view name, NameCase wanted, source::SourceSpan)>;

/// @brief Checks the names that the declarations of a file introduce.
///
/// Local variables and parameters are checked where they are declared. Names
/// of `extern` functions follow the other language.
/// @param program The file.
/// @param report Called for each name in a wrong case.
void check_name_cases(const ast::Program& program, const CaseReport& report);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_NAME_CASE_HPP
