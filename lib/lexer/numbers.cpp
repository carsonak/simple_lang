/// @file
/// @brief Number literals.

#include "slang/lexer/lexer.hpp"
#include "slang/support/format.hpp"

#include "characters.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include "slang/diag/codes.hpp"

namespace slang::lexer {

using diag::Code;

namespace {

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

} // namespace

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
        diag_.report(
            Code::L0002,
            support::format("invalid {} literal '{}'",
                        is_float ? "floating-point" : "integer", lexeme),
            source::SourceSpan{start, len},
            is_float ? "check fractional digits, exponent, and '_' separators"
                     : "check digits and underscore separators for base");
        return make_token(TokenKind::Invalid, start, std::move(lexeme));
    }

    return make_token(is_float ? TokenKind::Float : TokenKind::Integer, start,
                      std::move(lexeme));
}

} // namespace slang::lexer
