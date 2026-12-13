#ifndef SLANG_LEXER_TOKEN_HPP
#define SLANG_LEXER_TOKEN_HPP

#include <cstdint>
#include <string>
#include <string_view>

#include "slang/source/source_buffer.hpp"

namespace slang::lexer {

/// Lexical token kinds supported by the C++23 core frontend.
enum class TokenKind : std::uint8_t {
    EndOfFile,
    Invalid,

    CommentLine,
    CommentBlock,

    Identifier,
    Integer,
    String,

    KwBreak,
    KwElif,
    KwElse,
    KwExit,
    KwFalse,
    KwFor,
    KwFun,
    KwIf,
    KwIn,
    KwReturn,
    KwTrue,
    KwAnd,
    KwOr,
    KwNot,

    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Caret,
    Equal,
    EqualEqual,
    BangEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    PlusEqual,
    MinusEqual,
    StarEqual,
    SlashEqual,
    PercentEqual,
    CaretEqual,
    Dot,

    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,
    RBracket,
    Comma,
    Semicolon,
    Backslash,
};

/// Single lexical token anchored to a SourceSpan.
struct Token {
    TokenKind kind = TokenKind::Invalid;
    std::string lexeme;
    source::SourceSpan span;

    friend bool operator==(const Token&, const Token&) = default;
};

[[nodiscard]] std::string_view to_string(TokenKind kind) noexcept;
[[nodiscard]] std::string format_token(const Token& token);

} // namespace slang::lexer

#endif // SLANG_LEXER_TOKEN_HPP
