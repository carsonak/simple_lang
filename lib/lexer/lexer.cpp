/// @file
/// @brief Implementation of slang::lexer::Lexer.

#include "slang/lexer/lexer.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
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

/// @brief Validates whether @p ch is a legal digit for a supported literal base.
/// @param ch Candidate digit character.
/// @param radix Literal radix (`2`, `8`, `10`, `16`, or `62`).
/// @return `true` if @p ch belongs to the digit set of @p radix.
constexpr bool is_valid_digit_for_base(char ch, int radix) noexcept
{
    if (radix == 2) return ch == '0' || ch == '1';
    if (radix == 8) return ch >= '0' && ch <= '7';
    if (radix == 10) return ch >= '0' && ch <= '9';
    if (radix == 16) return hex_digit_value(ch) >= 0;
    if (radix == 62) {
        return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') ||
               (ch >= 'a' && ch <= 'z');
    }
    return false;
}

/// @brief Encodes a validated Unicode scalar value (`0..0x10FFFF`, non-surrogate) as UTF-8.
/// @param out Destination UTF-8 string buffer.
/// @param cp Unicode scalar code point.
void append_utf8(std::string& out, std::uint32_t cp)
{
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

/// @brief Computes expected UTF-8 sequence length from a lead byte.
/// @param lead First byte of a UTF-8 sequence.
/// @return Sequence byte length (`1..4`), or `0` if @p lead is not a valid UTF-8 lead byte.
constexpr std::size_t utf8_sequence_length(unsigned char lead) noexcept
{
    if ((lead & 0x80U) == 0U) return 1;
    if ((lead & 0xE0U) == 0xC0U) return 2;
    if ((lead & 0xF0U) == 0xE0U) return 3;
    if ((lead & 0xF8U) == 0xF0U) return 4;
    return 0;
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
    // Sorted strictly in ASCII lexicographic order for O(log K) binary search.
    static constexpr std::array<Entry, 34> kKeywords = {{
        {"Self", TokenKind::KwSelfType},
        {"and", TokenKind::KwAnd},
        {"as", TokenKind::KwAs},
        {"break", TokenKind::KwBreak},
        {"const", TokenKind::KwConst},
        {"continue", TokenKind::KwContinue},
        {"cor", TokenKind::KwCor},
        {"elif", TokenKind::KwElif},
        {"else", TokenKind::KwElse},
        {"enum", TokenKind::KwEnum},
        {"false", TokenKind::KwFalse},
        {"finally", TokenKind::KwFinally},
        {"for", TokenKind::KwFor},
        {"fun", TokenKind::KwFun},
        {"if", TokenKind::KwIf},
        {"import", TokenKind::KwImport},
        {"interface", TokenKind::KwInterface},
        {"match", TokenKind::KwMatch},
        {"move", TokenKind::KwMove},
        {"mut", TokenKind::KwMut},
        {"not", TokenKind::KwNot},
        {"or", TokenKind::KwOr},
        {"packed", TokenKind::KwPacked},
        {"pub", TokenKind::KwPub},
        {"region", TokenKind::KwRegion},
        {"return", TokenKind::KwReturn},
        {"self", TokenKind::KwSelf},
        {"struct", TokenKind::KwStruct},
        {"then", TokenKind::KwThen},
        {"true", TokenKind::KwTrue},
        {"type", TokenKind::KwType},
        {"var", TokenKind::KwVar},
        {"wait", TokenKind::KwWait},
        {"yield", TokenKind::KwYield},
    }};

    static_assert(std::ranges::is_sorted(
        kKeywords, [](const Entry& a, const Entry& b) { return a.word < b.word; }));

    const auto it = std::ranges::lower_bound(
        kKeywords, text, {}, &Entry::word);
    if (it != kKeywords.end() && it->word == text)
        return it->kind;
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

bool Lexer::decode_escape_sequence(std::string& out, bool is_char_literal)
{
    const auto slash_end = reader_.location();
    const source::SourceLocation esc_start{
        slash_end.line,
        slash_end.column > 1 ? slash_end.column - 1 : 1,
        slash_end.offset > 0 ? slash_end.offset - 1 : 0,
        slash_end.file,
    };

    auto next = reader_.peek();
    if (!next.has_value() || *next == '\n')
        return false;

    const char e = *reader_.advance();
    switch (e) {
    case '"': out.push_back('"'); return true;
    case '\'': out.push_back('\''); return true;
    case '\\': out.push_back('\\'); return true;
    case 'n': out.push_back('\n'); return true;
    case 't': out.push_back('\t'); return true;
    case 'r': out.push_back('\r'); return true;
    case '0': out.push_back('\0'); return true;
    case 'x': {
        auto h1 = reader_.peek(0);
        auto h2 = reader_.peek(1);
        const int v1 = h1 ? hex_digit_value(*h1) : -1;
        const int v2 = h2 ? hex_digit_value(*h2) : -1;
        if (v1 < 0 || v2 < 0) {
            diag_.report_error(
                "L0003", "invalid hexadecimal escape sequence",
                source::SourceSpan{esc_start, 2},
                "expected two hex digits after '\\x' (e.g. '\\x7F')");
            return false;
        }
        reader_.advance();
        reader_.advance();
        const std::uint32_t byte_val =
            static_cast<std::uint32_t>((v1 << 4) | v2);
        if (is_char_literal)
            append_utf8(out, byte_val);
        else
            out.push_back(static_cast<char>(byte_val));
        return true;
    }
    case 'u': {
        if (reader_.peek() != '{') {
            diag_.report_error(
                "L0003", "invalid unicode escape sequence",
                source::SourceSpan{esc_start, 2},
                "expected braced hex code point '\\u{...}'");
            return false;
        }
        reader_.advance(); // consume '{'
        std::uint32_t cp = 0;
        std::size_t digits = 0;
        bool bad_digit = false;
        while (auto ch = reader_.peek()) {
            if (*ch == '}') {
                reader_.advance();
                if (digits == 0 || digits > 6 || bad_digit ||
                    cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
                    const std::size_t len = std::max<std::size_t>(
                        2, reader_.location().offset - esc_start.offset);
                    diag_.report_error(
                        "L0003", "invalid unicode scalar value in '\\u{...}'",
                        source::SourceSpan{esc_start, len},
                        "use 1..6 hex digits in 0..10FFFF excluding surrogates");
                    return false;
                }
                append_utf8(out, cp);
                return true;
            }
            if (*ch == '\n' || *ch == '"' || *ch == '\'')
                break;
            const int v = hex_digit_value(*reader_.advance());
            if (v < 0) {
                bad_digit = true;
            } else {
                ++digits;
                if (digits <= 6)
                    cp = (cp << 4U) | static_cast<std::uint32_t>(v);
            }
        }
        const std::size_t len = std::max<std::size_t>(
            2, reader_.location().offset - esc_start.offset);
        diag_.report_error(
            "L0003", "unterminated unicode escape sequence",
            source::SourceSpan{esc_start, len},
            "close unicode escape with '}'");
        return false;
    }
    default: break;
    }

    diag_.report_error(
        "L0003", std::format("unknown escape sequence '\\{}'", e),
        source::SourceSpan{esc_start, 2},
        "supported escapes: \\\", \\', \\\\, \\n, \\t, \\r, \\0, \\xNN, \\u{...}");
    return false;
}

Token Lexer::lex_comment_line(source::SourceLocation start)
{
    // `///` (not `////`) is preserved as a doc-comment line.
    bool is_doc = false;
    if (reader_.peek() == '/' && reader_.peek(1) != '/') {
        reader_.advance();
        is_doc = true;
    }

    std::string body;
    while (auto ch = reader_.peek()) {
        if (*ch == '\n')
            break;
        if (*ch == '\r' && reader_.peek(1) == '\n')
            break;
        body.push_back(*reader_.advance());
    }
    return make_token(is_doc ? TokenKind::DocCommentLine
                             : TokenKind::CommentLine,
                      start, std::move(body));
}

Token Lexer::lex_comment_block(source::SourceLocation start)
{
    // `/**` (not `/**/` or `/***`) opens a doc-comment block while still
    // tracking arbitrary nested `/* ... */` depth.
    bool is_doc = false;
    if (reader_.peek() == '*' && reader_.peek(1) != '*' &&
        reader_.peek(1) != '/') {
        reader_.advance();
        is_doc = true;
    }

    std::string body;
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

    return make_token(is_doc ? TokenKind::DocCommentBlock
                             : TokenKind::CommentBlock,
                      start, std::move(body));
}

Token Lexer::lex_identifier_or_keyword(source::SourceLocation start, char first)
{
    // Format string prefix `f"..."` enters stateful interpolation mode.
    if (first == 'f' && reader_.peek() == '"') {
        reader_.advance();
        fstring_stack_.push_back(FStringFrame{.in_expr = false, .delimiter_depth = 0});
        return make_token(TokenKind::FStringStart, start);
    }

    // Byte string `b"..."`: the same escapes, giving bytes rather than text.
    if (first == 'b' && reader_.peek() == '"') {
        reader_.advance();
        Token token = lex_string(start);
        if (token.kind == TokenKind::String)
            token.kind = TokenKind::ByteString;
        return token;
    }

    // Raw string prefix `r"..."` or `r#+"..."#+` without breaking identifier `r`.
    if (first == 'r') {
        std::size_t hashes = 0;
        while (reader_.peek(hashes) == '#')
            ++hashes;
        if (reader_.peek(hashes) == '"') {
            for (std::size_t i = 0; i < hashes; ++i)
                reader_.advance();
            reader_.advance(); // consume opening '"'
            return lex_raw_string(start, hashes);
        }
    }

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
    bool is_float = false;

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
        // Decimal exponent `e`/`E` breaks out of the integer loop for float parsing.
        if (radix == 10 && (*ch == 'e' || *ch == 'E'))
            break;
        if (is_id_continue(*ch)) {
            invalid = true;
            prev_underscore = false;
            lexeme.push_back(*reader_.advance());
            continue;
        }
        break;
    }

    // Decimal fractional part: only consume `.` when followed by an ASCII digit
    // so method calls like `123.abs()` remain unambiguous.
    if (radix == 10 && !has_prefix && reader_.peek() == '.' &&
        reader_.peek(1).has_value() && is_ascii_digit(*reader_.peek(1))) {
        is_float = true;
        if (prev_underscore)
            invalid = true;
        prev_underscore = false;
        lexeme.push_back(*reader_.advance()); // '.'

        std::size_t frac_digits = 0;
        while (auto ch = reader_.peek()) {
            if (*ch == '_') {
                if (frac_digits == 0 || prev_underscore)
                    invalid = true;
                prev_underscore = true;
                lexeme.push_back(*reader_.advance());
                continue;
            }
            if (is_ascii_digit(*ch)) {
                prev_underscore = false;
                ++frac_digits;
                lexeme.push_back(*reader_.advance());
                continue;
            }
            break;
        }
        if (frac_digits == 0)
            invalid = true;
    }

    // Decimal scientific exponent: `1e10`, `3.14e-2`, `2_5E+3`.
    if (radix == 10 && !has_prefix &&
        (reader_.peek() == 'e' || reader_.peek() == 'E')) {
        is_float = true;
        if (prev_underscore)
            invalid = true;
        prev_underscore = false;
        lexeme.push_back(*reader_.advance()); // 'e' or 'E'

        if (reader_.peek() == '+' || reader_.peek() == '-')
            lexeme.push_back(*reader_.advance());

        std::size_t exp_digits = 0;
        while (auto ch = reader_.peek()) {
            if (*ch == '_') {
                if (exp_digits == 0 || prev_underscore)
                    invalid = true;
                prev_underscore = true;
                lexeme.push_back(*reader_.advance());
                continue;
            }
            if (is_ascii_digit(*ch)) {
                prev_underscore = false;
                ++exp_digits;
                lexeme.push_back(*reader_.advance());
                continue;
            }
            if (is_id_continue(*ch)) {
                invalid = true;
                prev_underscore = false;
                lexeme.push_back(*reader_.advance());
                continue;
            }
            break;
        }
        if (exp_digits == 0)
            invalid = true;
    }

    // Consume any remaining malformed alphanumeric tail (e.g. `1.5foo`).
    while (auto ch = reader_.peek()) {
        if (!is_id_continue(*ch))
            break;
        invalid = true;
        prev_underscore = false;
        lexeme.push_back(*reader_.advance());
    }

    if (digit_count == 0 || prev_underscore || invalid) {
        const std::size_t len =
            std::max<std::size_t>(1, reader_.location().offset - start.offset);
        diag_.report_error(
            "L0002",
            std::format("invalid {} literal '{}'",
                        is_float ? "floating-point" : "integer", lexeme),
            source::SourceSpan{start, len},
            is_float ? "check fractional digits, exponent, and '_' separators"
                     : "check digits and underscore separators for base");
        return make_token(TokenKind::Invalid, start, std::move(lexeme));
    }

    return make_token(is_float ? TokenKind::Float : TokenKind::Integer, start,
                      std::move(lexeme));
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
            auto next = reader_.peek();
            if (!next.has_value() || *next == '\n')
                break;
            if (!decode_escape_sequence(decoded, false))
                bad_escape = true;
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

Token Lexer::lex_raw_string(source::SourceLocation start,
                            std::size_t hash_count)
{
    std::string raw;
    while (auto ch = reader_.advance()) {
        if (*ch == '"') {
            bool closed = true;
            for (std::size_t i = 0; i < hash_count; ++i) {
                if (reader_.peek(i) != '#') {
                    closed = false;
                    break;
                }
            }
            if (closed) {
                for (std::size_t i = 0; i < hash_count; ++i)
                    reader_.advance();
                return make_token(TokenKind::String, start, std::move(raw));
            }
        }
        raw.push_back(*ch);
    }

    const std::size_t len =
        std::max<std::size_t>(1, reader_.location().offset - start.offset);
    diag_.report_error("L0007", "unterminated raw string literal",
                       source::SourceSpan{start, len},
                       "close raw string with matching '\"' and '#' delimiters");
    return make_token(TokenKind::Invalid, start);
}

Token Lexer::lex_char(source::SourceLocation start)
{
    auto first = reader_.peek();
    if (!first.has_value() || *first == '\n') {
        const std::size_t len =
            std::max<std::size_t>(1, reader_.location().offset - start.offset);
        diag_.report_error("L0008", "unterminated character literal",
                           source::SourceSpan{start, len},
                           "add closing '\\'' for character literal");
        return make_token(TokenKind::Invalid, start);
    }
    if (*first == '\'') {
        reader_.advance();
        diag_.report_error("L0008", "empty character literal",
                           source::SourceSpan{start, 2},
                           "character literals must contain exactly one Unicode scalar");
        return make_token(TokenKind::Invalid, start);
    }

    std::string scalar;
    bool valid = true;
    const char c = *reader_.advance();
    if (c == '\\') {
        if (!decode_escape_sequence(scalar, true))
            valid = false;
    } else {
        const auto lead = static_cast<unsigned char>(c);
        const std::size_t seq_len = utf8_sequence_length(lead);
        if (seq_len == 0) {
            valid = false;
        } else {
            scalar.push_back(c);
            for (std::size_t i = 1; i < seq_len; ++i) {
                auto cont = reader_.peek();
                if (!cont.has_value() ||
                    (static_cast<unsigned char>(*cont) & 0xC0U) != 0x80U) {
                    valid = false;
                    break;
                }
                scalar.push_back(*reader_.advance());
            }
        }
    }

    if (reader_.peek() == '\'') {
        reader_.advance();
        if (!valid)
            return make_token(TokenKind::Invalid, start);
        return make_token(TokenKind::Char, start, std::move(scalar));
    }

    // Recover by scanning to the closing quote or end of line.
    bool found_close = false;
    while (auto ch = reader_.peek()) {
        if (*ch == '\n')
            break;
        if (*ch == '\'') {
            reader_.advance();
            found_close = true;
            break;
        }
        reader_.advance();
    }

    const std::size_t len =
        std::max<std::size_t>(1, reader_.location().offset - start.offset);
    if (found_close) {
        diag_.report_error(
            "L0008", "character literal contains multiple characters",
            source::SourceSpan{start, len},
            "use double quotes \"...\" for multi-character strings");
    } else {
        diag_.report_error("L0008", "unterminated character literal",
                           source::SourceSpan{start, len},
                           "add closing '\\'' before end of line");
    }
    return make_token(TokenKind::Invalid, start);
}

Token Lexer::lex_fstring_text()
{
    const auto start = reader_.location();
    auto ch = reader_.peek();
    if (!ch.has_value() || *ch == '\n') {
        fstring_stack_.pop_back();
        diag_.report_error("L0004", "unterminated format string literal",
                           source::SourceSpan{start, 1},
                           "add closing '\"' before end of line");
        return make_token(TokenKind::Invalid, start);
    }

    if (*ch == '"') {
        reader_.advance();
        fstring_stack_.pop_back();
        return make_token(TokenKind::FStringEnd, start);
    }

    if (*ch == '{' && reader_.peek(1) != '{') {
        reader_.advance();
        fstring_stack_.back().in_expr = true;
        fstring_stack_.back().delimiter_depth = 0;
        return make_token(TokenKind::FStringExprStart, start);
    }

    if (*ch == '}' && reader_.peek(1) != '}') {
        reader_.advance();
        diag_.report_error(
            "L0009", "unmatched '}' in format string",
            source::SourceSpan{start, 1},
            "use '}}' to emit a literal '}' character");
        return make_token(TokenKind::Invalid, start, "}");
    }

    std::string text;
    bool bad_escape = false;
    while (auto cur = reader_.peek()) {
        if (*cur == '"' || *cur == '\n')
            break;
        if (*cur == '{') {
            if (reader_.peek(1) == '{') {
                reader_.advance();
                reader_.advance();
                text.push_back('{');
                continue;
            }
            break;
        }
        if (*cur == '}') {
            if (reader_.peek(1) == '}') {
                reader_.advance();
                reader_.advance();
                text.push_back('}');
                continue;
            }
            break;
        }

        const char c = *reader_.advance();
        if (c == '\\') {
            auto next = reader_.peek();
            if (!next.has_value() || *next == '\n') {
                fstring_stack_.pop_back();
                const std::size_t len = std::max<std::size_t>(
                    1, reader_.location().offset - start.offset);
                diag_.report_error("L0004", "unterminated format string literal",
                                   source::SourceSpan{start, len},
                                   "add closing '\"' before end of line");
                return make_token(TokenKind::Invalid, start);
            }
            if (!decode_escape_sequence(text, false))
                bad_escape = true;
        } else {
            text.push_back(c);
        }
    }

    if (bad_escape)
        return make_token(TokenKind::Invalid, start);
    return make_token(TokenKind::FStringText, start, std::move(text));
}

Token Lexer::lex_fstring_format_spec(source::SourceLocation start)
{
    std::string spec;
    while (auto ch = reader_.peek()) {
        if (*ch == '}')
            return make_token(TokenKind::FStringFormatSpec, start, std::move(spec));
        if (*ch == '\n' || *ch == '"')
            break;
        spec.push_back(*reader_.advance());
    }

    if (!fstring_stack_.empty())
        fstring_stack_.pop_back();
    const std::size_t len =
        std::max<std::size_t>(1, reader_.location().offset - start.offset);
    diag_.report_error("L0010", "unterminated format specifier",
                       source::SourceSpan{start, len},
                       "close format specifier with '}'");
    return make_token(TokenKind::Invalid, start, std::move(spec));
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
    case '+':
        return make_token(consume_if('=') ? TokenKind::PlusEqual : TokenKind::Plus,
                          start);
    case '-':
        if (consume_if('>'))
            return make_token(TokenKind::Arrow, start);
        return make_token(consume_if('=') ? TokenKind::MinusEqual : TokenKind::Minus,
                          start);
    case '*':
        if (consume_if('*')) {
            return make_token(consume_if('=') ? TokenKind::StarStarEqual
                                              : TokenKind::StarStar,
                              start);
        }
        return make_token(consume_if('=') ? TokenKind::StarEqual : TokenKind::Star,
                          start);
    case '/':
        return make_token(consume_if('=') ? TokenKind::SlashEqual : TokenKind::Slash,
                          start);
    case '%':
        return make_token(consume_if('=') ? TokenKind::PercentEqual
                                          : TokenKind::Percent,
                          start);
    case '&':
        return make_token(consume_if('=') ? TokenKind::AmpEqual : TokenKind::Amp,
                          start);
    case '|':
        return make_token(consume_if('=') ? TokenKind::PipeEqual : TokenKind::Pipe,
                          start);
    case '^':
        return make_token(consume_if('=') ? TokenKind::CaretEqual : TokenKind::Caret,
                          start);
    case '~': return make_token(TokenKind::Tilde, start);
    case '=':
        if (consume_if('>'))
            return make_token(TokenKind::FatArrow, start);
        return make_token(consume_if('=') ? TokenKind::EqualEqual : TokenKind::Equal,
                          start);
    case '<':
        if (consume_if('<')) {
            return make_token(consume_if('=') ? TokenKind::LessLessEqual
                                              : TokenKind::LessLess,
                              start);
        }
        if (consume_if('='))
            return make_token(TokenKind::LessEqual, start);
        if (consume_if('-'))
            return make_token(TokenKind::LeftArrow, start);
        return make_token(TokenKind::Less, start);
    case '>':
        if (consume_if('>')) {
            return make_token(consume_if('=') ? TokenKind::GreaterGreaterEqual
                                              : TokenKind::GreaterGreater,
                              start);
        }
        return make_token(consume_if('=') ? TokenKind::GreaterEqual
                                          : TokenKind::Greater,
                          start);
    case '!':
        if (consume_if('='))
            return make_token(TokenKind::BangEqual, start);
        if (consume_if('['))
            return make_token(TokenKind::GenericOpen, start);
        diag_.report_error("L0005", "unexpected character '!'",
                           source::SourceSpan{start, 1},
                           "use 'not' for logical negation, '!=', or '!['");
        return make_token(TokenKind::Invalid, start, "!");
    case '.':
        if (consume_if('{'))
            return make_token(TokenKind::DotLBrace, start);
        if (consume_if('.'))
            return make_token(TokenKind::DotDot, start);
        return make_token(TokenKind::Dot, start);
    case ':': return make_token(TokenKind::Colon, start);
    case '?': return make_token(TokenKind::Question, start);
    case '@': return make_token(TokenKind::At, start);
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
            "L0006", std::format("unexpected character '{}'", first),
            source::SourceSpan{start, 1});
        return make_token(TokenKind::Invalid, start, std::string(1, first));
    }
}

Token Lexer::next_token()
{
    while (true) {
        if (!fstring_stack_.empty() && !fstring_stack_.back().in_expr)
            return lex_fstring_text();

        skip_whitespace();
        const auto start = reader_.location();
        auto ch = reader_.advance();
        if (!ch.has_value()) {
            if (!fstring_stack_.empty()) {
                fstring_stack_.clear();
                diag_.report_error("L0004", "unterminated format string expression",
                                   source::SourceSpan{start, 1},
                                   "close interpolated expression with '}' and '\"'");
            }
            return make_token(TokenKind::EndOfFile, start);
        }

        if (*ch == '/' && reader_.peek() == '/') {
            reader_.advance();
            Token comment = lex_comment_line(start);
            const bool emit = comment.kind == TokenKind::DocCommentLine
                                  ? (options_.emit_doc_comments ||
                                     options_.emit_comments)
                                  : options_.emit_comments;
            if (emit)
                return comment;
            continue;
        }
        if (*ch == '/' && reader_.peek() == '*') {
            reader_.advance();
            Token comment = lex_comment_block(start);
            if (comment.kind == TokenKind::Invalid)
                return comment;
            const bool emit = comment.kind == TokenKind::DocCommentBlock
                                  ? (options_.emit_doc_comments ||
                                     options_.emit_comments)
                                  : options_.emit_comments;
            if (emit)
                return comment;
            continue;
        }

        // Format-string expression termination (`}`) and format specifier (`:spec`)
        // trigger only at top-level delimiter depth inside `{ ... }`.
        if (!fstring_stack_.empty() && fstring_stack_.back().in_expr) {
            auto& frame = fstring_stack_.back();
            if (*ch == '}' && frame.delimiter_depth == 0) {
                frame.in_expr = false;
                return make_token(TokenKind::FStringExprEnd, start);
            }
            if (*ch == ':' && frame.delimiter_depth == 0)
                return lex_fstring_format_spec(start);
        }

        if (is_id_start(*ch))
            return lex_identifier_or_keyword(start, *ch);
        if (is_ascii_digit(*ch))
            return lex_number(start, *ch);
        if (*ch == '"')
            return lex_string(start);
        if (*ch == '\'')
            return lex_char(start);

        Token tok = lex_operator_or_punct(start, *ch);
        if (!fstring_stack_.empty() && fstring_stack_.back().in_expr) {
            auto& frame = fstring_stack_.back();
            if (tok.kind == TokenKind::LBrace ||
                tok.kind == TokenKind::DotLBrace ||
                tok.kind == TokenKind::LParen ||
                tok.kind == TokenKind::LBracket ||
                tok.kind == TokenKind::GenericOpen) {
                ++frame.delimiter_depth;
            } else if ((tok.kind == TokenKind::RBrace ||
                        tok.kind == TokenKind::RParen ||
                        tok.kind == TokenKind::RBracket) &&
                       frame.delimiter_depth > 0) {
                --frame.delimiter_depth;
            }
        }
        return tok;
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
