/// @file
/// @brief Implementation of slang::lexer::Lexer.

#include "slang/lexer/lexer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <string_view>

namespace slang::lexer {

namespace {

/// @brief Tests whether @p ch is an ASCII decimal digit (`0..9`).
/// @param ch Character to classify.
/// @return `true` if `'0' <= ch <= '9'`.
constexpr bool is_ascii_digit(char ch) noexcept
{
    return ch >= '0' && ch <= '9';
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

/// @brief Validates whether @p ch is a legal digit for a supported literal base.
/// @param ch Candidate digit character.
/// @param radix Literal radix (`2`, `8`, `10`, `16`, or `62`).
/// @return `true` if @p ch belongs to the digit set of @p radix.
constexpr bool is_valid_digit_for_base(char ch, int radix) noexcept
{
    if (radix == 2) return ch == '0' || ch == '1';
    if (radix == 8) return ch >= '0' && ch <= '7';
    if (radix == 10) return ch >= '0' && ch <= '9';
    if (radix == 16) {
        return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F') ||
               (ch >= 'a' && ch <= 'f');
    }
    if (radix == 62) {
        return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
               (ch >= 'a' && ch <= 'z');
    }
    return false;
}

/// @brief Maps a scanned identifier spelling to its keyword TokenKind if reserved.
/// @param text Identifier text.
/// @return Matching keyword TokenKind, or TokenKind::Identifier.
TokenKind classify_keyword(std::string_view text) noexcept
{
    struct Entry {
        std::string_view word;
        TokenKind kind;
    };
    static constexpr std::array<Entry, 14> kKeywords = {{
        {"and", TokenKind::KwAnd},
        {"break", TokenKind::KwBreak},
        {"elif", TokenKind::KwElif},
        {"else", TokenKind::KwElse},
        {"exit", TokenKind::KwExit},
        {"false", TokenKind::KwFalse},
        {"for", TokenKind::KwFor},
        {"fun", TokenKind::KwFun},
        {"if", TokenKind::KwIf},
        {"in", TokenKind::KwIn},
        {"not", TokenKind::KwNot},
        {"or", TokenKind::KwOr},
        {"return", TokenKind::KwReturn},
        {"true", TokenKind::KwTrue},
    }};

    for (const auto& entry : kKeywords) {
        if (entry.word == text)
            return entry.kind;
    }
    return TokenKind::Identifier;
}

} // namespace

Lexer::Lexer(const source::SourceBuffer& buffer, diag::DiagnosticEngine& diag,
             support::Logger* logger, LexerOptions options) noexcept
    : reader_(buffer), diag_(diag), logger_(logger), options_(options)
{
}

void Lexer::skip_whitespace()
{
    while (auto ch = reader_.peek()) {
        if (*ch == ' ' || *ch == '\t' || *ch == '\r' || *ch == '\n' ||
            *ch == '\v' || *ch == '\f') {
            reader_.advance();
        } else {
            break;
        }
    }
}

Token Lexer::make_token(TokenKind kind, source::SourceLocation start,
                        std::string lexeme)
{
    const std::size_t end_off = reader_.location().offset;
    const std::size_t len = end_off > start.offset ? (end_off - start.offset) : 1;
    Token tok{
        .kind = kind,
        .lexeme = std::move(lexeme),
        .span = source::SourceSpan{start, len},
    };
    if (logger_ != nullptr) {
        logger_->log_lazy(support::LogLevel::Trace,
                          support::LogCategory::Lexer,
                          [&tok]() { return format_token(tok); });
    }
    return tok;
}

Token Lexer::lex_comment_line(source::SourceLocation start)
{
    std::string body;
    while (auto ch = reader_.peek()) {
        if (*ch == '\n')
            break;
        if (*ch == '\r' && reader_.peek(1) == '\n')
            break;
        body.push_back(*reader_.advance());
    }
    return make_token(TokenKind::CommentLine, start, std::move(body));
}

Token Lexer::lex_comment_block(source::SourceLocation start)
{
    std::string body;
    // Track nesting depth so inner `/* ... */` comments never prematurely close
    // outer block comments (preserving future doc-comment / directive nesting).
    int depth = 1;

    while (depth > 0) {
        auto ch = reader_.advance();
        if (!ch.has_value()) {
            unclosed_block_comment_ = true;
            diag_.report_error(
                "L0001", "unterminated block comment",
                source::SourceSpan{start, 2},
                "add closing '*/' before end of file");
            return make_token(TokenKind::Invalid, start);
        }

        if (*ch == '/' && reader_.peek() == '*') {
            body.push_back(*ch);
            body.push_back(*reader_.advance());
            ++depth;
        } else if (*ch == '*' && reader_.peek() == '/') {
            reader_.advance();
            --depth;
            if (depth > 0)
                body += "*/";
        } else {
            body.push_back(*ch);
        }
    }

    return make_token(TokenKind::CommentBlock, start, std::move(body));
}

Token Lexer::lex_identifier_or_keyword(source::SourceLocation start, char first)
{
    // Future hook: single-letter literal prefixes such as f"..." can check
    // (first == 'f' && reader_.peek() == '"') here without breaking `f` ids.
    std::string ident;
    ident.push_back(first);

    while (auto ch = reader_.peek()) {
        if (!is_id_continue(*ch))
            break;
        ident.push_back(*reader_.advance());
    }

    const TokenKind kind = classify_keyword(ident);
    return make_token(kind, start,
                      kind == TokenKind::Identifier ? std::move(ident)
                                                    : std::string{});
}

Token Lexer::lex_number(source::SourceLocation start, char first)
{
    std::string lexeme;
    lexeme.push_back(first);
    int radix = 10;
    bool has_prefix = false;

    if (first == '0' && reader_.peek()) {
        const char p = *reader_.peek();
        if (p == 'b' || p == 'B') {
            radix = 2;
            has_prefix = true;
        } else if (p == 'o' || p == 'O') {
            radix = 8;
            has_prefix = true;
        } else if (p == 'x' || p == 'X') {
            radix = 16;
            has_prefix = true;
        } else if (p == 'z' || p == 'Z') {
            radix = 62;
            has_prefix = true;
        }
        if (has_prefix)
            lexeme.push_back(*reader_.advance());
    }

    std::size_t digit_count = has_prefix ? 0 : 1;
    bool prev_underscore = false;
    bool invalid = false;

    while (auto ch = reader_.peek()) {
        if (*ch == '_') {
            if (digit_count == 0 || prev_underscore)
                invalid = true;
            prev_underscore = true;
            lexeme.push_back(*reader_.advance());
            continue;
        }
        if (is_valid_digit_for_base(*ch, radix)) {
            prev_underscore = false;
            ++digit_count;
            lexeme.push_back(*reader_.advance());
            continue;
        }
        if (is_id_continue(*ch)) {
            // Consume any invalid trailing alphanumeric tail so diagnostics
            // highlight the entire malformed literal in a single error.
            invalid = true;
            prev_underscore = false;
            lexeme.push_back(*reader_.advance());
            continue;
        }
        break;
    }

    if (digit_count == 0 || prev_underscore || invalid) {
        const std::size_t len =
            std::max<std::size_t>(1, reader_.location().offset - start.offset);
        diag_.report_error("L0002",
                           std::format("invalid integer literal '{}'", lexeme),
                           source::SourceSpan{start, len},
                           "check digits and underscore separators for base");
        return make_token(TokenKind::Invalid, start, std::move(lexeme));
    }

    return make_token(TokenKind::Integer, start, std::move(lexeme));
}

Token Lexer::lex_string(source::SourceLocation start)
{
    std::string decoded;
    bool bad_escape = false;

    while (auto ch = reader_.peek()) {
        if (*ch == '"') {
            reader_.advance();
            if (bad_escape)
                return make_token(TokenKind::Invalid, start);
            return make_token(TokenKind::String, start, std::move(decoded));
        }
        if (*ch == '\n')
            break;

        const char c = *reader_.advance();
        if (c == '\\') {
            const auto esc_loc = reader_.location();
            auto next = reader_.peek();
            if (!next.has_value() || *next == '\n')
                break;

            const char e = *reader_.advance();
            switch (e) {
            case '"': decoded.push_back('"'); break;
            case '\\': decoded.push_back('\\'); break;
            case 'n': decoded.push_back('\n'); break;
            case 't': decoded.push_back('\t'); break;
            case 'r': decoded.push_back('\r'); break;
            case '0': decoded.push_back('\0'); break;
            default:
                bad_escape = true;
                diag_.report_error(
                    "L0003",
                    std::format("unknown escape sequence '\\{}'", e),
                    source::SourceSpan{
                        source::SourceLocation{esc_loc.line,
                                               esc_loc.column > 1
                                                   ? esc_loc.column - 1
                                                   : 1,
                                               esc_loc.offset > 0
                                                   ? esc_loc.offset - 1
                                                   : 0},
                        2},
                    "supported escapes: \\\", \\\\, \\n, \\t, \\r, \\0");
                break;
            }
        } else {
            decoded.push_back(c);
        }
    }

    const std::size_t len =
        std::max<std::size_t>(1, reader_.location().offset - start.offset);
    diag_.report_error("L0004", "unterminated string literal",
                       source::SourceSpan{start, len},
                       "add closing '\"' before end of line");
    return make_token(TokenKind::Invalid, start);
}

Token Lexer::lex_operator_or_punct(source::SourceLocation start, char first)
{
    auto consume_if = [this](char expected) -> bool {
        if (reader_.peek() == expected) {
            reader_.advance();
            return true;
        }
        return false;
    };

    switch (first) {
    case '+': return make_token(consume_if('=') ? TokenKind::PlusEqual : TokenKind::Plus, start);
    case '-': return make_token(consume_if('=') ? TokenKind::MinusEqual : TokenKind::Minus, start);
    case '*': return make_token(consume_if('=') ? TokenKind::StarEqual : TokenKind::Star, start);
    case '%': return make_token(consume_if('=') ? TokenKind::PercentEqual : TokenKind::Percent, start);
    case '^': return make_token(consume_if('=') ? TokenKind::CaretEqual : TokenKind::Caret, start);
    case '=': return make_token(consume_if('=') ? TokenKind::EqualEqual : TokenKind::Equal, start);
    case '<': return make_token(consume_if('=') ? TokenKind::LessEqual : TokenKind::Less, start);
    case '>': return make_token(consume_if('=') ? TokenKind::GreaterEqual : TokenKind::Greater, start);
    case '!':
        if (consume_if('='))
            return make_token(TokenKind::BangEqual, start);
        diag_.report_error("L0005", "unexpected character '!'",
                           source::SourceSpan{start, 1},
                           "use 'not' for logical negation or '!='");
        return make_token(TokenKind::Invalid, start, "!");
    case '/':
        return make_token(consume_if('=') ? TokenKind::SlashEqual : TokenKind::Slash, start);
    case '.': return make_token(TokenKind::Dot, start);
    case '(': return make_token(TokenKind::LParen, start);
    case ')': return make_token(TokenKind::RParen, start);
    case '{': return make_token(TokenKind::LBrace, start);
    case '}': return make_token(TokenKind::RBrace, start);
    case '[': return make_token(TokenKind::LBracket, start);
    case ']': return make_token(TokenKind::RBracket, start);
    case ',': return make_token(TokenKind::Comma, start);
    case ';': return make_token(TokenKind::Semicolon, start);
    case '\\': return make_token(TokenKind::Backslash, start);
    default:
        diag_.report_error(
            "L0006",
            std::format("unexpected character '{}'", first),
            source::SourceSpan{start, 1});
        return make_token(TokenKind::Invalid, start, std::string(1, first));
    }
}

Token Lexer::next_token()
{
    while (true) {
        skip_whitespace();
        const auto start = reader_.location();
        auto ch = reader_.advance();
        if (!ch.has_value())
            return make_token(TokenKind::EndOfFile, start);

        if (*ch == '/' && reader_.peek() == '/') {
            reader_.advance();
            Token comment = lex_comment_line(start);
            if (options_.emit_comments)
                return comment;
            continue;
        }
        if (*ch == '/' && reader_.peek() == '*') {
            reader_.advance();
            Token comment = lex_comment_block(start);
            if (comment.kind == TokenKind::Invalid || options_.emit_comments)
                return comment;
            continue;
        }

        if (is_id_start(*ch))
            return lex_identifier_or_keyword(start, *ch);
        if (is_ascii_digit(*ch))
            return lex_number(start, *ch);
        if (*ch == '"')
            return lex_string(start);
        return lex_operator_or_punct(start, *ch);
    }
}

std::vector<Token> Lexer::tokenize_all()
{
    support::ScopedPhaseTimer timer(logger_, support::LogCategory::Lexer,
                                    "tokenize_all");
    std::vector<Token> tokens;

    while (true) {
        Token tok = next_token();
        if (tok.kind == TokenKind::EndOfFile) {
            tokens.push_back(std::move(tok));
            break;
        }
        tokens.push_back(std::move(tok));
    }

    if (logger_ != nullptr) {
        logger_->log_lazy(support::LogLevel::Debug,
                          support::LogCategory::Lexer, [&tokens]() {
                              return std::format("lexed {} tokens (incl. EOF)",
                                                 tokens.size());
                          });
    }
    return tokens;
}

} // namespace slang::lexer
