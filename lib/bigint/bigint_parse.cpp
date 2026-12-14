/// @file
/// @brief Multi-radix BigInt parsing (`2..62`, `0b`/`0o`/`0x`/`0z`) and accurate chunked formatting.

#include "bigint_internal.hpp"

#include <algorithm>
#include <limits>
#include <string>

namespace slang::bigint {

namespace {

constexpr std::string_view kBase62Alphabet =
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

/// @brief Decodes a single digit character for @p radix.
/// @param ch Candidate ASCII digit character.
/// @param radix Target base in `[2, 62]`.
/// @param allow_lower_hex Permits lowercase `a..f` for `0x` literals.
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

/// @brief Validates digit characters and `_` separators, returning the clean digit string.
/// @param body Raw digit slice after sign and optional prefix.
/// @param radix Base in `[2, 62]`.
/// @param allow_lower_hex Whether lowercase `a..f` is permitted.
/// @return Clean digit string, or BigIntError::InvalidFormat.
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

/// @brief Computes maximal chunk `(digits_per_chunk, radix^digits_per_chunk)` fitting inside `uint64_t`.
/// @param radix Target base in `[2, 62]`.
/// @return Pair `{chunk_digits, chunk_base}`.
std::pair<std::size_t, std::uint64_t> max_u64_chunk(int radix) noexcept
{
    const auto r = static_cast<std::uint64_t>(radix);
    constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
    std::size_t digits = 1;
    std::uint64_t power = r;
    while (power <= kMax / r) {
        power *= r;
        ++digits;
    }
    return {digits, power};
}

/// @brief O(N) bit-packing parser for power-of-two radices (`2`, `8`, `16`).
/// @param digits Validated digit sequence.
/// @param bits_per_digit `1` (bin), `3` (oct), or `4` (hex).
/// @param radix `2`, `8`, or `16`.
/// @param negative Sign flag.
/// @param allow_lower_hex Lowercase hex flag.
/// @return Normalized BigInt.
BigInt parse_pow2_fast(std::string_view digits, std::size_t bits_per_digit,
                       int radix, bool negative, bool allow_lower_hex)
{
    std::size_t first_nz = 0;
    while (first_nz < digits.size() && digits[first_nz] == '0')
        ++first_nz;
    if (first_nz == digits.size())
        return BigInt{};

    const std::string_view trimmed = digits.substr(first_nz);
    const std::size_t total_bits = trimmed.size() * bits_per_digit;
    std::vector<std::uint64_t> limbs((total_bits + 63U) / 64U, 0ULL);

    std::size_t bit_pos = 0;
    for (std::size_t i = trimmed.size(); i > 0; --i) {
        const auto d = static_cast<std::uint64_t>(
            decode_digit(trimmed[i - 1], radix, allow_lower_hex));
        const std::size_t limb_idx = bit_pos / 64U;
        const std::size_t bit_off = bit_pos % 64U;
        limbs[limb_idx] |= (d << bit_off);
        if (bit_off + bits_per_digit > 64U && limb_idx + 1 < limbs.size())
            limbs[limb_idx + 1] |= (d >> (64U - bit_off));
        bit_pos += bits_per_digit;
    }
    return LimbOps::make(std::move(limbs), negative);
}

/// @brief Parses any radix `2..62` using maximal 64-bit chunks (`10^19` for base 10, `62^10` for base 62).
/// @param digits Validated digit string.
/// @param radix Base in `[2, 62]`.
/// @param negative Sign flag.
/// @param allow_lower_hex Lowercase hex flag.
/// @return Normalized BigInt.
BigInt parse_chunked_radix(std::string_view digits, int radix, bool negative,
                           bool allow_lower_hex)
{
    std::size_t first_nz = 0;
    while (first_nz < digits.size() && digits[first_nz] == '0')
        ++first_nz;
    if (first_nz == digits.size())
        return BigInt{};

    const std::string_view trimmed = digits.substr(first_nz);
    const auto [chunk_digits, _] = max_u64_chunk(radix);
    const auto u_radix = static_cast<std::uint64_t>(radix);

    std::vector<std::uint64_t> acc{0ULL};
    std::size_t i = 0;
    while (i < trimmed.size()) {
        const std::size_t take = std::min(chunk_digits, trimmed.size() - i);
        std::uint64_t block_mul = 1;
        std::uint64_t block_val = 0;
        for (std::size_t k = 0; k < take; ++k) {
            const auto d = static_cast<std::uint64_t>(
                decode_digit(trimmed[i + k], radix, allow_lower_hex));
            block_mul *= u_radix;
            block_val = (block_val * u_radix) + d;
        }
        acc = LimbOps::mul_small(acc, block_mul);
        LimbOps::add_small_inplace(acc, block_val);
        i += take;
    }
    return LimbOps::make(std::move(acc), negative);
}

/// @brief O(N) bit-unpacking formatter for power-of-two radices (`2`, `8`, `16`).
/// @param limbs Non-zero little-endian base-2^64 limbs.
/// @param bits_per_digit `1`, `3`, or `4`.
/// @param negative Sign flag.
/// @return Formatted string.
std::string format_pow2_fast(std::span<const std::uint64_t> limbs,
                             std::size_t bits_per_digit, bool negative)
{
    const std::uint64_t mask = (std::uint64_t{1} << bits_per_digit) - 1ULL;
    const std::size_t total_bits =
        (limbs.size() - 1U) * 64U +
        static_cast<std::size_t>(64 - std::countl_zero(limbs.back()));
    const std::size_t num_digits =
        (total_bits + bits_per_digit - 1U) / bits_per_digit;

    std::string out;
    out.reserve(num_digits + (negative ? 1U : 0U));
    if (negative)
        out.push_back('-');

    for (std::size_t d = num_digits; d > 0; --d) {
        const std::size_t bit_pos = (d - 1U) * bits_per_digit;
        const std::size_t limb_idx = bit_pos / 64U;
        const std::size_t bit_off = bit_pos % 64U;
        std::uint64_t val = (limbs[limb_idx] >> bit_off) & mask;
        if (bit_off + bits_per_digit > 64U && limb_idx + 1 < limbs.size()) {
            val |= (limbs[limb_idx + 1] << (64U - bit_off)) & mask;
        }
        out.push_back(kBase62Alphabet[static_cast<std::size_t>(val)]);
    }
    return out;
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

    if (radix == 2) return parse_pow2_fast(*digits, 1, 2, negative, false);
    if (radix == 8) return parse_pow2_fast(*digits, 3, 8, negative, false);
    if (radix == 16)
        return parse_pow2_fast(*digits, 4, 16, negative, allow_lower_hex);
    return parse_chunked_radix(*digits, radix, negative, allow_lower_hex);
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

    if (radix == 2) return parse_pow2_fast(*digits, 1, 2, negative, false);
    if (radix == 8) return parse_pow2_fast(*digits, 3, 8, negative, false);
    if (radix == 16) return parse_pow2_fast(*digits, 4, 16, negative, false);
    return parse_chunked_radix(*digits, radix, negative, false);
}

std::string BigInt::to_string() const
{
    if (is_zero())
        return "0";
    if (is_inline_) {
        std::string out = std::to_string(inline_limb_);
        if (is_negative_)
            out.insert(out.begin(), '-');
        return out;
    }
    return to_string(10).value();
}

std::expected<std::string, BigIntError> BigInt::to_string(int radix) const
{
    if (radix < 2 || radix > 62)
        return std::unexpected(BigIntError::InvalidRadix);
    if (is_zero())
        return std::string("0");

    const auto sp = limbs_span();
    if (radix == 2) return format_pow2_fast(sp, 1, is_negative_);
    if (radix == 8) return format_pow2_fast(sp, 3, is_negative_);
    if (radix == 16) return format_pow2_fast(sp, 4, is_negative_);

    // Chunked division by maximal `radix^k < 2^64` (e.g. 10^19 for base 10, 62^10 for base 62)
    // is ~10x-19x faster than single-digit division and trivially verifiable.
    const auto [chunk_digits, chunk_base] = max_u64_chunk(radix);
    const auto u_radix = static_cast<std::uint64_t>(radix);

    std::vector<std::uint64_t> work(sp.begin(), sp.end());
    std::vector<std::uint64_t> chunks;
    while (!(work.size() == 1 && work[0] == 0ULL)) {
        auto [q, rem] = LimbOps::divmod_small(work, chunk_base);
        chunks.push_back(rem);
        work = std::move(q);
    }

    std::string out;
    out.reserve(chunks.size() * chunk_digits + 2);
    if (is_negative_)
        out.push_back('-');

    // Emit most-significant chunk without leading zeros.
    {
        std::uint64_t top = chunks.back();
        std::string seg;
        while (top > 0) {
            seg.push_back(kBase62Alphabet[static_cast<std::size_t>(top % u_radix)]);
            top /= u_radix;
        }
        std::reverse(seg.begin(), seg.end());
        out += seg;
    }

    // Emit lower chunks zero-padded to exact `chunk_digits` width.
    for (std::size_t i = chunks.size() - 1; i > 0; --i) {
        std::uint64_t c = chunks[i - 1];
        std::string seg(chunk_digits, '0');
        for (std::size_t k = chunk_digits; k > 0 && c > 0; --k) {
            seg[k - 1] = kBase62Alphabet[static_cast<std::size_t>(c % u_radix)];
            c /= u_radix;
        }
        out += seg;
    }

    return out;
}

} // namespace slang::bigint
