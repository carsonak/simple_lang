/// @file
/// @brief Core BigInt constructors (SVO), ordering, conversions, bit-length, and shifts.

#include "bigint_internal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace slang::bigint {

BigInt::BigInt() noexcept : inline_limb_(0U), is_inline_(true), is_negative_(false)
{
}

BigInt::BigInt(std::int64_t value) noexcept
    : is_inline_(true), is_negative_(value < 0)
{
    // Negate in unsigned arithmetic so INT64_MIN never triggers signed overflow UB.
    inline_limb_ =
        is_negative_ ? (std::uint64_t{0} - static_cast<std::uint64_t>(value))
                     : static_cast<std::uint64_t>(value);
}

BigInt BigInt::from_u64(std::uint64_t value) noexcept
{
    BigInt out;
    out.inline_limb_ = value;
    out.is_inline_ = true;
    out.is_negative_ = false;
    return out;
}

BigInt::BigInt(std::vector<std::uint64_t> limbs, bool negative) noexcept
{
    set_limbs(std::move(limbs), negative);
}

void BigInt::set_limbs(std::vector<std::uint64_t> limbs, bool negative) noexcept
{
    LimbOps::trim(limbs);
    if (limbs.size() == 1) {
        inline_limb_ = limbs[0];
        heap_limbs_.clear();
        is_inline_ = true;
        is_negative_ = (inline_limb_ != 0U) && negative;
    } else {
        inline_limb_ = 0U;
        heap_limbs_ = std::move(limbs);
        is_inline_ = false;
        is_negative_ = negative;
    }
}

BigInt BigInt::from_twos_complement_words(std::span<const std::uint64_t> words,
                                          bool is_signed)
{
    if (words.empty())
        return BigInt{};

    const bool neg = is_signed && ((words.back() >> 63U) != 0ULL);
    if (!neg) {
        std::vector<std::uint64_t> limbs(words.begin(), words.end());
        return BigInt(std::move(limbs), false);
    }

    // Two's-complement magnitude = (~words) + 1.
    std::vector<std::uint64_t> mag(words.size(), 0U);
    u128 carry = 1;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const u128 sum = static_cast<u128>(~words[i]) + carry;
        mag[i] = static_cast<std::uint64_t>(sum);
        carry = sum >> 64U;
    }
    if (carry > 0)
        mag.push_back(static_cast<std::uint64_t>(carry));
    return BigInt(std::move(mag), true);
}

std::vector<std::uint64_t>
BigInt::to_twos_complement_words(std::size_t bit_width) const
{
    const std::size_t word_count = (bit_width + 63U) / 64U;
    std::vector<std::uint64_t> out(word_count == 0 ? 1U : word_count, 0ULL);
    const auto src = limbs_span();

    if (!is_negative_) {
        for (std::size_t i = 0; i < std::min(out.size(), src.size()); ++i)
            out[i] = src[i];
    } else {
        // Two's complement: (~mag) + 1 truncated to word_count words.
        u128 carry = 1;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const std::uint64_t w = (i < src.size()) ? src[i] : 0ULL;
            const u128 sum = static_cast<u128>(~w) + carry;
            out[i] = static_cast<std::uint64_t>(sum);
            carry = sum >> 64U;
        }
    }

    const std::size_t rem_bits = bit_width % 64U;
    if (rem_bits != 0U)
        out.back() &= (std::uint64_t{1} << rem_bits) - 1ULL;
    return out;
}

std::expected<std::int64_t, BigIntError> BigInt::to_i64() const noexcept
{
    if (!is_inline_)
        return std::unexpected(BigIntError::Overflow);
    constexpr std::uint64_t kMaxPos =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (!is_negative_) {
        if (inline_limb_ > kMaxPos)
            return std::unexpected(BigIntError::Overflow);
        return static_cast<std::int64_t>(inline_limb_);
    }
    constexpr std::uint64_t kMaxNegMag = kMaxPos + 1ULL; // 2^63
    if (inline_limb_ > kMaxNegMag)
        return std::unexpected(BigIntError::Overflow);
    if (inline_limb_ == kMaxNegMag)
        return std::numeric_limits<std::int64_t>::min();
    return -static_cast<std::int64_t>(inline_limb_);
}

std::expected<std::uint64_t, BigIntError> BigInt::to_u64() const noexcept
{
    if (is_negative_ || !is_inline_)
        return std::unexpected(BigIntError::Overflow);
    return inline_limb_;
}

double BigInt::to_double() const noexcept
{
    if (is_zero())
        return 0.0;
    const auto sp = limbs_span();
    double acc = 0.0;
    // Start from the most-significant limb; only top 2 limbs affect 53-bit IEEE-754 mantissa.
    const std::size_t top = sp.size();
    const std::size_t start = top > 3 ? (top - 3) : 0;
    for (std::size_t i = top; i > start; --i)
        acc = std::ldexp(acc, 64) + static_cast<double>(sp[i - 1]);
    if (start > 0)
        acc = std::ldexp(acc, static_cast<int>(start * 64));
    return is_negative_ ? -acc : acc;
}

bool BigInt::is_zero() const noexcept
{
    return is_inline_ && inline_limb_ == 0U;
}

bool BigInt::is_even() const noexcept
{
    const auto sp = limbs_span();
    return (sp[0] & 1ULL) == 0ULL;
}

std::size_t BigInt::bit_length() const noexcept
{
    if (is_zero())
        return 0;
    const auto sp = limbs_span();
    const std::size_t top_bits =
        static_cast<std::size_t>(64 - std::countl_zero(sp.back()));
    return (sp.size() - 1U) * 64U + top_bits;
}

BigInt BigInt::abs() const
{
    BigInt copy = *this;
    copy.is_negative_ = false;
    return copy;
}

BigInt BigInt::operator+() const { return *this; }

BigInt BigInt::operator-() const
{
    if (is_zero())
        return *this;
    BigInt copy = *this;
    copy.is_negative_ = !copy.is_negative_;
    return copy;
}

BigInt BigInt::shift_left_limbs(std::size_t count) const
{
    if (is_zero() || count == 0)
        return *this;

    const auto sp = limbs_span();
    std::vector<std::uint64_t> shifted(count + sp.size(), 0ULL);
    std::copy(sp.begin(), sp.end(),
              shifted.begin() + static_cast<std::ptrdiff_t>(count));
    return BigInt(std::move(shifted), is_negative_);
}

BigInt BigInt::shift_right_limbs(std::size_t count) const
{
    if (count == 0)
        return *this;
    const auto sp = limbs_span();
    if (count >= sp.size())
        return BigInt{};

    std::vector<std::uint64_t> shifted(
        sp.begin() + static_cast<std::ptrdiff_t>(count), sp.end());
    return BigInt(std::move(shifted), is_negative_);
}

std::string_view to_string(BigIntError err) noexcept
{
    switch (err) {
    case BigIntError::InvalidFormat: return "invalid integer format";
    case BigIntError::InvalidRadix: return "radix must be in range 2..62";
    case BigIntError::DivisionByZero: return "division by zero";
    case BigIntError::NegativeExponent: return "negative exponent";
    case BigIntError::Overflow: return "integer conversion overflow";
    case BigIntError::DomainError: return "mathematical domain error";
    }
    return "unknown bigint error";
}

void LimbOps::trim(std::vector<std::uint64_t>& limbs) noexcept
{
    while (limbs.size() > 1 && limbs.back() == 0ULL)
        limbs.pop_back();
    if (limbs.empty())
        limbs.push_back(0ULL);
}

std::strong_ordering
LimbOps::compare_abs(std::span<const std::uint64_t> a,
                     std::span<const std::uint64_t> b) noexcept
{
    if (a.size() != b.size())
        return a.size() <=> b.size();

    for (std::size_t i = a.size(); i > 0; --i) {
        if (a[i - 1] != b[i - 1])
            return a[i - 1] <=> b[i - 1];
    }
    return std::strong_ordering::equal;
}

bool operator==(const BigInt& lhs, const BigInt& rhs) noexcept
{
    return (lhs <=> rhs) == std::strong_ordering::equal;
}

std::strong_ordering operator<=>(const BigInt& lhs, const BigInt& rhs) noexcept
{
    if (lhs.is_negative_ != rhs.is_negative_)
        return lhs.is_negative_ ? std::strong_ordering::less
                                : std::strong_ordering::greater;

    const auto mag_cmp = LimbOps::compare_abs(lhs.limbs_span(), rhs.limbs_span());
    if (!lhs.is_negative_)
        return mag_cmp;

    if (mag_cmp == std::strong_ordering::less)
        return std::strong_ordering::greater;
    if (mag_cmp == std::strong_ordering::greater)
        return std::strong_ordering::less;
    return std::strong_ordering::equal;
}

bool operator==(const BigInt& lhs, std::int64_t rhs) noexcept
{
    return (lhs <=> BigInt(rhs)) == std::strong_ordering::equal;
}

std::strong_ordering operator<=>(const BigInt& lhs, std::int64_t rhs) noexcept
{
    return lhs <=> BigInt(rhs);
}

} // namespace slang::bigint
