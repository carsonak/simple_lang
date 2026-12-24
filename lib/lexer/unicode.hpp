/// @file
/// @brief Which characters may stand in a name (UAX #31), and the checks on names written with
///        letters beyond ASCII.
#ifndef SLANG_LIB_LEXER_UNICODE_HPP
#define SLANG_LIB_LEXER_UNICODE_HPP

#include "slang/source/source_reader.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace slang::lexer {

/// @brief A character decoded from UTF-8.
struct CodePoint {
  char32_t value = 0;   ///< The character; 0 when the bytes are not UTF-8.
  std::size_t size = 0; ///< Its length in bytes; 0 when not UTF-8.
};

/// @brief Decodes the character whose first byte is @p lead and whose other bytes are the next ones
///        in @p reader, from @p offset on.
/// @param lead The first byte, already read or peeked.
/// @param reader The source, which is only peeked.
/// @param offset How far ahead the second byte is.
/// @return The character, or a size of 0 for bytes that are not UTF-8.
[[nodiscard]] CodePoint decode_after(char lead, source::SourceReader& reader, std::size_t offset);

/// @brief Tells whether a character beyond ASCII may start a name (`XID_Start`).
/// @param c The character.
/// @return `true` when it may.
[[nodiscard]] bool is_xid_start(char32_t c) noexcept;

/// @brief Tells whether a character beyond ASCII may continue a name (`XID_Continue`).
/// @param c The character.
/// @return `true` when it may.
[[nodiscard]] bool is_xid_continue(char32_t c) noexcept;

/// @brief Checks that a name is in Unicode normal form C.
/// @param name The name, in UTF-8.
/// @return `std::nullopt` when it is; otherwise its spelling in NFC where the table knows it, or an
///         empty string.
[[nodiscard]] std::optional<std::string> nfc_problem(std::string_view name);

/// @brief Finds two scripts mixed in one name, such as a Cyrillic letter among Latin ones, which
///        makes names that look alike differ.
/// @param name The name, in UTF-8.
/// @return The two scripts' names, joined by " and ", or an empty string.
/// @note Only Cyrillic beside Latin or Greek counts; see the definition.
[[nodiscard]] std::string mixed_scripts(std::string_view name);

/// @brief How to report a character that starts no token.
struct LookAlike {
  bool is_visible = true;     ///< Whether it can be seen in an editor.
  std::string_view hint = {}; ///< What was meant, for the characters that copied text brings.
};

/// @brief Describes a character that programs get from copied text.
/// @param c The character.
/// @return What a report on it needs.
[[nodiscard]] LookAlike look_alike(char32_t c) noexcept;

/// @brief The version of Unicode the tables come from.
/// @return For example "17.0.0".
[[nodiscard]] std::string_view unicode_version() noexcept;

} // namespace slang::lexer

#endif // SLANG_LIB_LEXER_UNICODE_HPP
