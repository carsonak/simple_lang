/// @file
/// @brief Classes of characters.

#ifndef SLANG_LIB_LEXER_CHARACTERS_HPP
#define SLANG_LIB_LEXER_CHARACTERS_HPP


namespace slang::lexer {

/// @brief Tests whether @p ch is an ASCII decimal digit (`0..9`).
/// @param ch Character to classify.
/// @return `true` if `'0' <= ch <= '9'`.
constexpr bool is_ascii_digit(char ch) noexcept
{
    return ch >= '0' && ch <= '9';
}

/// @brief Decodes a single ASCII hex digit (`0..9`, `A..F`, `a..f`).
/// @param ch Candidate hex digit character.
/// @return Numeric value in `[0, 15]`, or `-1` if invalid.
constexpr int hex_digit_value(char ch) noexcept
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'A' && ch <= 'F') return (ch - 'A') + 10;
    if (ch >= 'a' && ch <= 'f') return (ch - 'a') + 10;
    return -1;
}

/// @brief Tests whether @p ch can begin an identifier (`[A-Za-z_]`).
/// @param ch Character to classify.
/// @return `true` if @p ch is an ASCII letter or underscore.
constexpr bool is_id_start(char ch) noexcept
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

/// @brief Tests whether @p ch can continue an identifier (`[A-Za-z0-9_]`).
/// @param ch Character to classify.
/// @return `true` if @p ch is ASCII alphanumeric or underscore.
constexpr bool is_id_continue(char ch) noexcept
{
    return is_id_start(ch) || is_ascii_digit(ch);
}

} // namespace slang::lexer

#endif // SLANG_LIB_LEXER_CHARACTERS_HPP
