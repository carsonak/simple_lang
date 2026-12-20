/// @file
/// @brief Character, string, and format string literals.

#include "slang/lexer/lexer.hpp"
#include "slang/support/format.hpp"

#include "characters.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include "slang/diag/codes.hpp"

namespace slang::lexer {

using diag::Code;

namespace {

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

} // namespace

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
            diag_.report(
                Code::L0003, "invalid hexadecimal escape sequence",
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
            diag_.report(
                Code::L0003, "invalid unicode escape sequence",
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
                    diag_.report(
                        Code::L0003, "invalid unicode scalar value in '\\u{...}'",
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
        diag_.report(
            Code::L0003, "unterminated unicode escape sequence",
            source::SourceSpan{esc_start, len},
            "close unicode escape with '}'");
        return false;
    }
    default: break;
    }

    diag_.report(
        Code::L0003, support::format("unknown escape sequence '\\{}'", e),
        source::SourceSpan{esc_start, 2},
        "supported escapes: \\\", \\', \\\\, \\n, \\t, \\r, \\0, \\xNN, \\u{...}");
    return false;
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
    diag_.report(Code::L0004, "unterminated string literal",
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
    diag_.report(Code::L0007, "unterminated raw string literal",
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
        diag_.report(Code::L0008, "unterminated character literal",
                     source::SourceSpan{start, len},
                     "add closing '\\'' for character literal");
        return make_token(TokenKind::Invalid, start);
    }
    if (*first == '\'') {
        reader_.advance();
        diag_.report(Code::L0008, "empty character literal",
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
        diag_.report(
            Code::L0008, "character literal contains multiple characters",
            source::SourceSpan{start, len},
            "use double quotes \"...\" for multi-character strings");
    } else {
        diag_.report(Code::L0008, "unterminated character literal",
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
        diag_.report(Code::L0004, "unterminated format string literal",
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
        diag_.report(
            Code::L0009, "unmatched '}' in format string",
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
                diag_.report(Code::L0004, "unterminated format string literal",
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

    // The quote ends the string; it does not start another.
    if (reader_.peek() == '"')
        reader_.advance();
    if (!fstring_stack_.empty())
        fstring_stack_.pop_back();
    const std::size_t len =
        std::max<std::size_t>(1, reader_.location().offset - start.offset);
    diag_.report(Code::L0010, "unterminated format specifier",
                 source::SourceSpan{start, len},
                 "close format specifier with '}'");
    return make_token(TokenKind::Invalid, start, std::move(spec));
}

} // namespace slang::lexer
