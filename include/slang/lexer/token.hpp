/// @file
/// @brief Lexical token kinds, Token struct, and token formatting helpers.

#ifndef SLANG_LEXER_TOKEN_HPP
#define SLANG_LEXER_TOKEN_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include "slang/source/source_buffer.hpp"

namespace slang {
/// @brief Lexical analysis types and tokenizer implementation.
namespace lexer {

/// @brief Lexical token kinds supported by the C++23 core frontend.
enum class TokenKind : std::uint8_t {
    EndOfFile, ///< End-of-input sentinel token.
    Invalid,   ///< Lexically malformed token (accompanied by a Diagnostic).

    CommentLine,  ///< `// ...` single-line comment.
    CommentBlock, ///< Nested `/* ... */` block comment.

    Identifier, ///< User identifier (`[A-Za-z_][A-Za-z0-9_]*`).
    Integer,    ///< Decimal or prefixed (`0b`, `0o`, `0x`, `0z`) integer literal.
    String,     ///< Double-quoted string literal with escape sequences decoded.

    KwBreak,  ///< `break` keyword.
    KwElif,   ///< `elif` keyword.
    KwElse,   ///< `else` keyword.
    KwExit,   ///< `exit` keyword.
    KwFalse,  ///< `false` boolean literal keyword.
    KwFor,    ///< `for` loop keyword.
    KwFun,    ///< `fun` function declaration keyword.
    KwIf,     ///< `if` conditional keyword.
    KwIn,     ///< `in` range-iteration keyword.
    KwReturn, ///< `return` keyword.
    KwTrue,   ///< `true` boolean literal keyword.
    KwAnd,    ///< Logical `and` keyword operator.
    KwOr,     ///< Logical `or` keyword operator.
    KwNot,    ///< Logical `not` keyword operator.

    Plus,         ///< `+` operator.
    Minus,        ///< `-` operator.
    Star,         ///< `*` operator.
    Slash,        ///< `/` operator.
    Percent,      ///< `%` operator.
    Caret,        ///< `^` operator.
    Equal,        ///< `=` assignment operator.
    EqualEqual,   ///< `==` equality operator.
    BangEqual,    ///< `!=` inequality operator.
    Less,         ///< `<` operator.
    LessEqual,    ///< `<=` operator.
    Greater,      ///< `>` operator.
    GreaterEqual, ///< `>=` operator.
    PlusEqual,    ///< `+=` compound assignment.
    MinusEqual,   ///< `-=` compound assignment.
    StarEqual,    ///< `*=` compound assignment.
    SlashEqual,   ///< `/=` compound assignment.
    PercentEqual, ///< `%=` compound assignment.
    CaretEqual,   ///< `^=` compound assignment.
    Dot,          ///< `.` member access operator.

    LParen,    ///< `(` delimiter.
    RParen,    ///< `)` delimiter.
    LBrace,    ///< `{` delimiter.
    RBrace,    ///< `}` delimiter.
    LBracket,  ///< `[` delimiter.
    RBracket,  ///< `]` delimiter.
    Comma,     ///< `,` separator.
    Semicolon, ///< `;` statement terminator.
    Backslash, ///< `\\` punctuation token.
};

/// @brief Single lexical token anchored to its originating SourceSpan.
struct Token {
    TokenKind kind = TokenKind::Invalid; ///< Classification of the token.
    std::string lexeme;                  ///< Payload text for identifiers, literals, and comments.
    source::SourceSpan span;             ///< 1-based start location and byte length.

    /// @brief Compares two tokens for exact equality.
    /// @return `true` if kind, lexeme, and span all match.
    friend bool operator==(const Token&, const Token&) = default;
};

/// @brief Converts a TokenKind to its canonical uppercase token name.
/// @param kind Token kind to format.
/// @return Static string view naming @p kind.
[[nodiscard]] std::string_view to_string(TokenKind kind) noexcept;

/// @brief Formats a Token for human-readable CLI or trace output (`:line:col KIND`).
/// @param token Token to format.
/// @return Formatted single-line token description.
[[nodiscard]] std::string format_token(const Token& token);

} // namespace lexer
} // namespace slang

#endif // SLANG_LEXER_TOKEN_HPP
