/// @file
/// @brief Lexical token kinds, Token struct, and token formatting helpers.

#ifndef SLANG_LEXER_TOKEN_HPP
#define SLANG_LEXER_TOKEN_HPP

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "slang/source/source_buffer.hpp"

namespace slang {
/// @brief Lexical analysis types and tokenizer implementation.
namespace lexer {

/// @brief Lexical token kinds covering the full `simple_lang` grammar.
enum class TokenKind : std::uint8_t {
    EndOfFile, ///< End-of-input sentinel token.
    Invalid,   ///< Lexically malformed token (accompanied by a Diagnostic).

    CommentLine,     ///< `// ...` single-line comment.
    CommentBlock,    ///< Nested `/* ... */` block comment.
    DocCommentLine,  ///< `/// ...` single-line documentation comment.
    DocCommentBlock, ///< Nested `/** ... */` block documentation comment.

    Identifier, ///< User identifier (`[A-Za-z_][A-Za-z0-9_]*`).
    Integer,    ///< Untyped arbitrary-precision decimal or prefixed (`0b`, `0o`, `0x`, `0z`) integer literal.
    Float,      ///< Decimal or scientific floating-point literal (`3.14`, `1e10`).
    Char,       ///< Single-quoted Unicode scalar character literal (`'a'`, `'\u{1F600}'`).
    String,     ///< Decoded double-quoted (`"..."`) or raw (`r"..."` / `r#"..."#`) string literal.
    ByteString, ///< Decoded `b"..."` byte string literal.

    FStringStart,      ///< Opening `f"` of an interpolated format string.
    FStringText,       ///< Decoded literal text segment inside `f"..."`.
    FStringExprStart,  ///< Opening `{` of an interpolated expression in `f"..."`.
    FStringFormatSpec, ///< Format specifier text following `:` inside `{expr:spec}`.
    FStringExprEnd,    ///< Closing `}` of an interpolated expression in `f"..."`.
    FStringEnd,        ///< Closing `"` of an interpolated format string.

    KwAnd,       ///< Logical `and` keyword operator.
    KwAs,        ///< Type cast / import alias `as` keyword.
    KwBreak,     ///< `break` loop-exit keyword.
    KwConst,     ///< `const` immutable binding / constant declaration keyword.
    KwContinue,  ///< `continue` loop-iteration keyword.
    KwCor,       ///< `cor` call-site coroutine launch keyword.
    KwElse,      ///< `else` conditional fallback keyword.
    KwEnum,      ///< `enum` algebraic sum-type declaration keyword.
    KwFalse,     ///< `false` boolean literal keyword.
    KwFinally,   ///< `finally` post-loop cleanup clause keyword.
    KwFits,      ///< `fits` interface block and test keyword.
    KwFor,       ///< `for` unified loop keyword.
    KwFun,       ///< `fun` function / closure declaration keyword.
    KwOp,        ///< `op` operator method declaration keyword.
    KwIf,        ///< `if` conditional keyword.
    KwImport,    ///< `import` module import keyword.
    KwInterface, ///< `interface` structural interface declaration keyword.
    KwMatch,     ///< `match` exhaustive pattern-matching keyword.
    KwMove,      ///< `move` ownership-transfer keyword.
    KwMut,       ///< `mut` mutable pointer qualifier keyword.
    KwNot,       ///< Logical `not` unary keyword operator.
    KwOr,        ///< Logical `or` keyword operator.
    KwPacked,    ///< `packed` bit-packed struct qualifier keyword.
    KwPub,       ///< `pub` visibility modifier keyword.
    KwRegion,    ///< `region` arena block keyword.
    KwReturn,    ///< `return` function-exit keyword.
    KwSelf,      ///< `self` receiver parameter / value keyword.
    KwSelfType,  ///< `Self` enclosing type keyword.
    KwStruct,    ///< `struct` product-type declaration keyword.
    KwThen,      ///< `then` normal-loop-completion clause keyword.
    KwTrue,      ///< `true` boolean literal keyword.
    KwType,      ///< `type` type-alias declaration keyword.
    KwVar,       ///< `var` mutable binding keyword.
    KwWait,      ///< `wait` coroutine await keyword.
    KwYield,     ///< `yield` block-value production keyword.

    Plus,                ///< `+` addition / unary plus operator.
    Minus,               ///< `-` subtraction / unary minus operator.
    Star,                ///< `*` multiplication / pointer type prefix operator.
    StarStar,            ///< `**` right-associative exponentiation operator.
    Slash,               ///< `/` division operator.
    Percent,             ///< `%` remainder operator.
    Amp,                 ///< `&` bitwise AND / address-of suffix operator.
    Pipe,                ///< `|` bitwise OR operator.
    Caret,               ///< `^` bitwise XOR operator.
    Tilde,               ///< `~` bitwise NOT unary operator.
    LessLess,            ///< `<<` bitwise left-shift operator.
    GreaterGreater,      ///< `>>` bitwise right-shift operator.
    Equal,               ///< `=` assignment operator.
    EqualEqual,          ///< `==` equality operator.
    BangEqual,           ///< `!=` inequality operator.
    Less,                ///< `<` less-than operator.
    Spaceship,           ///< `<=>` three-way comparison operator.
    LessEqual,           ///< `<=` less-or-equal operator.
    Greater,             ///< `>` greater-than operator.
    GreaterEqual,        ///< `>=` greater-or-equal operator.
    PlusEqual,           ///< `+=` compound addition assignment.
    MinusEqual,          ///< `-=` compound subtraction assignment.
    StarEqual,           ///< `*=` compound multiplication assignment.
    StarStarEqual,       ///< `**=` compound exponentiation assignment.
    SlashEqual,          ///< `/=` compound division assignment.
    PercentEqual,        ///< `%=` compound remainder assignment.
    AmpEqual,            ///< `&=` compound bitwise AND assignment.
    PipeEqual,           ///< `|=` compound bitwise OR assignment.
    CaretEqual,          ///< `^=` compound bitwise XOR assignment.
    LessLessEqual,       ///< `<<=` compound left-shift assignment.
    GreaterGreaterEqual, ///< `>>=` compound right-shift assignment.
    Arrow,               ///< `->` function return-type arrow.
    FatArrow,            ///< `=>` match-arm arrow.
    LeftArrow,           ///< `<-` range-loop pull / channel send-recv arrow.
    GenericOpen,         ///< `![` bang-bracket generic parameter/argument opener.
    DotLBrace,           ///< `.{` struct literal opener.
    DotDot,              ///< `..` slice range operator.
    DotDotDot,           ///< `...`, which only errors mention.
    Dot,                 ///< `.` member access / postfix deref-addr prefix.
    Colon,               ///< `:` type annotation / `:label` / field separator.
    Question,            ///< `?` postfix error-propagation operator.
    At,                  ///< `@` call-site option prefix (`@(region: r)`).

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
    std::string lexeme;                  ///< Payload text for identifiers, literals, format specs, and comments.
    source::SourceSpan span;             ///< 1-based start location and byte length.

    /// @brief Compares two tokens for exact equality.
    /// @return `true` if kind, lexeme, and span all match.
    friend bool operator==(const Token&, const Token&) = default;
};

/// @brief Reports whether @p kind is a reserved language keyword.
/// @param kind Token kind to test.
/// @return `true` if @p kind is in the `Kw*` keyword range.
[[nodiscard]] constexpr bool is_keyword(TokenKind kind) noexcept
{
    return kind >= TokenKind::KwAnd && kind <= TokenKind::KwYield;
}

/// @brief Reports whether @p kind is a regular or documentation comment token.
/// @param kind Token kind to test.
/// @return `true` for line/block comments and doc comments.
[[nodiscard]] constexpr bool is_comment(TokenKind kind) noexcept
{
    return kind == TokenKind::CommentLine || kind == TokenKind::CommentBlock ||
           kind == TokenKind::DocCommentLine ||
           kind == TokenKind::DocCommentBlock;
}

/// @brief Converts a TokenKind to its canonical uppercase token name.
/// @param kind Token kind to format.
/// @return Static string view naming @p kind.
[[nodiscard]] std::string_view to_string(TokenKind kind) noexcept;

/// @brief Describes a token as a message to the user names it, by its source text.
/// @param token Token to describe, such as `')'`, `'fun'` or `the name 'x'`.
/// @return The description, quoted where it is source text.
[[nodiscard]] std::string describe(const Token& token);

/// @brief Lists every reserved word, in ASCII order.
/// @return The spellings, such as `fun` and `return`.
[[nodiscard]] std::span<const std::string_view> keywords() noexcept;

/// @brief Formats a Token for human-readable CLI or trace output (`:line:col KIND`).
/// @param token Token to format.
/// @return Formatted single-line token description.
[[nodiscard]] std::string format_token(const Token& token);

} // namespace lexer
} // namespace slang

#endif // SLANG_LEXER_TOKEN_HPP
