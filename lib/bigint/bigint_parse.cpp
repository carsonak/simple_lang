/// @file
/// @brief Multi-radix BigInt parsing (`2..62`, `0b`/`0o`/`0x`/`0z`) and formatting.

#include "bigint_internal.hpp"

#include <algorithm>
#include <string>

namespace slang::bigint {

namespace {

constexpr std::string_view kBase62Alphabet =
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

/// @brief Decodes a single digit character for @p radix.
/// @param ch Candidate ASCII digit character.
/// @param radix Target base in `[2, 62]`.
/// @param allow_lower_hex Permits lowercase `a..f` for `0x` literals even though `radix == 16`.
/// @return Numeric digit value in `[0, radix)`, or `-1` if invalid.
int decode_digit(char ch, int radix, bool allow_lower_hex) noexcept
{
    int value = -1;
    if (ch >= '0' && ch <= '9') {
        value = ch - '0';
    } else if (ch >= 'A' && ch <= 'Z') {
        value = (ch - 'A') + 10;
    } else if (ch >= 'a' && ch <= 'z') {
        if (radix >= 37)
            value = (ch - 'a') + 36;
        else if (allow_lower_hex && ch <= 'f')
            value = (ch - 'a') + 10;
    }

    if (value < 0 || value >= radix)
        return -1;
    return value;
}

/// @brief Validates digit characters and `_` separators, returning the stripped digit sequence.
/// @param body Raw digit slice after sign and optional radix prefix.
/// @param radix Base in `[2, 62]`.
/// @param allow_lower_hex Whether lowercase `a..f` is permitted for hex literals.
/// @return Clean digit string on success, or BigIntError::InvalidFormat.
std::expected<std::string, BigIntError>
extract_digits(std::string_view body, int radix, bool allow_lower_hex)
{
    if (body.empty() || body.front() == '_' || body.back() == '_')
        return std::unexpected(BigIntError::InvalidFormat);

    std::string digits;
    digits.reserve(body.size());
    bool prev_underscore = false;

    for (char ch : body) {
        if (ch == '_') {
            if (prev_underscore)
                return std::unexpected(BigIntError::InvalidFormat);
            prev_underscore = true;
            continue;
        }
        prev_underscore = false;

        if (decode_digit(ch, radix, allow_lower_hex) < 0)
            return std::unexpected(BigIntError::InvalidFormat);
        digits.push_back(ch);
    }

    if (digits.empty())
        return std::unexpected(BigIntError::InvalidFormat);
    return digits;
}

/// @brief Directly packs base-10 digit strings into 9-digit base-10^9 limbs in O(N).
/// @param digits Validated ASCII decimal digit string.
/// @param negative Sign flag.
/// @return Normalized BigInt.
BigInt parse_decimal_fast(std::string_view digits, bool negative)
{
    std::size_t first_nonzero = 0;
    while (first_nonzero < digits.size() && digits[first_nonzero] == '0')
        ++first_nonzero;

    if (first_nonzero == digits.size())
        return BigInt{};

    const std::string_view trimmed = digits.substr(first_nonzero);
    const std::size_t limb_count = (trimmed.size() + kBaseDigits - 1) / kBaseDigits;
    std::vector<std::uint32_t> limbs;
    limbs.reserve(limb_count);

    // Slice from least-significant to most-significant in 9-digit chunks.
    std::size_t end = trimmed.size();
    while (end > 0) {
        const std::size_t start = (end > kBaseDigits) ? (end - kBaseDigits) : 0;
        std::uint32_t val = 0;
        for (std::size_t i = start; i < end; ++i)
            val = (val * 10U) + static_cast<std::uint32_t>(trimmed[i] - '0');
        limbs.push_back(val);
        end = start;
    }

    return LimbOps::make(std::move(limbs), negative);
}

/// @brief Converts a validated arbitrary-radix digit string into base-10^9 limbs.
/// @param digits Validated digit sequence.
/// @param radix Base in `[2, 62]`.
/// @param negative Sign flag.
/// @param allow_lower_hex Whether lowercase `a..f` is permitted for hex literals.
/// @return Normalized BigInt.
BigInt parse_general_radix(std::string_view digits, int radix, bool negative,
                           bool allow_lower_hex)
{
    std::vector<std::uint32_t> acc{0U};
    const auto u_radix = static_cast<std::uint32_t>(radix);

    // Accumulate multiple digits per scalar chunk (< kBase) so big-limb
    // multiplication runs once per chunk rather than once per character.
    std::size_t chunk_digits = 1;
    std::uint64_t chunk_mul = u_radix;
    while (chunk_mul * u_radix < kBase && chunk_digits < 16) {
        chunk_mul *= u_radix;
        ++chunk_digits;
    }

    std::size_t i = 0;
    while (i < digits.size()) {
        const std::size_t take = std::min(chunk_digits, digits.size() - i);
        std::uint32_t block_mul = 1;
        std::uint32_t block_val = 0;
        for (std::size_t k = 0; k < take; ++k) {
            const int d = decode_digit(digits[i + k], radix, allow_lower_hex);
            block_mul *= u_radix;
            block_val = (block_val * u_radix) + static_cast<std::uint32_t>(d);
        }
        acc = LimbOps::mul_small(acc, block_mul);
        LimbOps::add_small_inplace(acc, block_val);
        i += take;
    }

    return LimbOps::make(std::move(acc), negative);
}

} // namespace

std::expected<BigInt, BigIntError> BigInt::parse(std::string_view text)
{
    if (text.empty())
        return std::unexpected(BigIntError::InvalidFormat);

    bool negative = false;
    if (text.front() == '-' || text.front() == '+') {
        negative = (text.front() == '-');
        text.remove_prefix(1);
    }

    if (text.empty())
        return std::unexpected(BigIntError::InvalidFormat);

    int radix = 10;
    bool allow_lower_hex = false;
    if (text.size() >= 2 && text[0] == '0') {
        const char p = text[1];
        if (p == 'b' || p == 'B') {
            radix = 2;
            text.remove_prefix(2);
        } else if (p == 'o' || p == 'O') {
            radix = 8;
            text.remove_prefix(2);
        } else if (p == 'x' || p == 'X') {
            radix = 16;
            allow_lower_hex = true;
            text.remove_prefix(2);
        } else if (p == 'z' || p == 'Z') {
            radix = 62;
            text.remove_prefix(2);
        }
    }

    auto digits = extract_digits(text, radix, allow_lower_hex);
    if (!digits)
        return std::unexpected(digits.error());

    if (radix == 10)
        return parse_decimal_fast(*digits, negative);
    return parse_general_radix(*digits, radix, negative, allow_lower_hex);
}

std::expected<BigInt, BigIntError> BigInt::parse_radix(std::string_view text,
                                                       int radix)
{
    if (radix < 2 || radix > 62)
        return std::unexpected(BigIntError::InvalidRadix);
    if (text.empty())
        return std::unexpected(BigIntError::InvalidFormat);

    bool negative = false;
    if (text.front() == '-' || text.front() == '+') {
        negative = (text.front() == '-');
        text.remove_prefix(1);
    }

    auto digits = extract_digits(text, radix, false);
    if (!digits)
        return std::unexpected(digits.error());

    if (radix == 10)
        return parse_decimal_fast(*digits, negative);
    return parse_general_radix(*digits, radix, negative, false);
}

std::expected<std::string, BigIntError> BigInt::to_string(int radix) const
{
    if (radix < 2 || radix > 62)
        return std::unexpected(BigIntError::InvalidRadix);
    if (radix == 10)
        return to_string();
    if (is_zero())
        return std::string("0");

    const auto u_radix = static_cast<std::uint32_t>(radix);
    std::vector<std::uint32_t> work = limbs_;
    std::string digits;

    while (!(work.size() == 1 && work[0] == 0U)) {
        auto [q, rem] = LimbOps::divmod_small(work, u_radix);
        digits.push_back(kBase62Alphabet[rem]);
        work = std::move(q);
    }

    if (is_negative_)
        digits.push_back('-');

    std::reverse(digits.begin(), digits.end());
    return digits;
}

} // namespace slang::bigint
