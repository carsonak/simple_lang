/// @file
/// @brief Core BigInt constructors, normalization, ordering, shifts, and base-10 formatting.

#include "bigint_internal.hpp"

#include <algorithm>
#include <format>

namespace slang::bigint {

BigInt::BigInt() noexcept : limbs_{0U}, is_negative_(false) {}

BigInt::BigInt(std::vector<std::uint32_t> limbs, bool negative) noexcept
    : limbs_(std::move(limbs)), is_negative_(negative)
{
    normalize();
}

BigInt::BigInt(std::int64_t value)
{
    if (value == 0) {
        limbs_ = {0U};
        is_negative_ = false;
        return;
    }

    is_negative_ = value < 0;
    // Negate in unsigned arithmetic so INT64_MIN never triggers signed overflow UB.
    std::uint64_t mag =
        is_negative_ ? (std::uint64_t{0} - static_cast<std::uint64_t>(value))
                     : static_cast<std::uint64_t>(value);
    while (mag > 0) {
        limbs_.push_back(static_cast<std::uint32_t>(mag % kBase));
        mag /= kBase;
    }
}

BigInt BigInt::from_u64(std::uint64_t value)
{
    if (value == 0)
        return BigInt{};

    std::vector<std::uint32_t> limbs;
    while (value > 0) {
        limbs.push_back(static_cast<std::uint32_t>(value % kBase));
        value /= kBase;
    }
    return BigInt(std::move(limbs), false);
}

void BigInt::normalize() noexcept
{
    LimbOps::trim(limbs_);
    // Canonical zero is always non-negative so equality and formatting stay unique.
    if (is_zero())
        is_negative_ = false;
}

bool BigInt::is_zero() const noexcept
{
    return limbs_.size() == 1 && limbs_[0] == 0U;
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

    std::vector<std::uint32_t> shifted(count + limbs_.size(), 0U);
    std::copy(limbs_.begin(), limbs_.end(),
              shifted.begin() + static_cast<std::ptrdiff_t>(count));
    return BigInt(std::move(shifted), is_negative_);
}

BigInt BigInt::shift_right_limbs(std::size_t count) const
{
    if (count == 0)
        return *this;
    if (count >= limbs_.size())
        return BigInt{};

    std::vector<std::uint32_t> shifted(
        limbs_.begin() + static_cast<std::ptrdiff_t>(count), limbs_.end());
    return BigInt(std::move(shifted), is_negative_);
}

std::string BigInt::to_string() const
{
    std::string out;
    out.reserve(limbs_.size() * kBaseDigits + 2);
    if (is_negative_ && !is_zero())
        out.push_back('-');

    // Most-significant limb has no leading zeros; lower limbs are zero-padded to 9 digits.
    out += std::to_string(limbs_.back());
    for (std::size_t i = limbs_.size() - 1; i > 0; --i)
        out += std::format("{:09}", limbs_[i - 1]);
    return out;
}

std::string_view to_string(BigIntError err) noexcept
{
    switch (err) {
    case BigIntError::InvalidFormat: return "invalid integer format";
    case BigIntError::InvalidRadix: return "radix must be in range 2..62";
    case BigIntError::DivisionByZero: return "division by zero";
    case BigIntError::NegativeExponent: return "negative exponent";
    }
    return "unknown bigint error";
}

void LimbOps::trim(std::vector<std::uint32_t>& limbs) noexcept
{
    while (limbs.size() > 1 && limbs.back() == 0U)
        limbs.pop_back();
    if (limbs.empty())
        limbs.push_back(0U);
}

std::strong_ordering
LimbOps::compare_abs(std::span<const std::uint32_t> a,
                     std::span<const std::uint32_t> b) noexcept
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

    const auto mag_cmp = LimbOps::compare_abs(lhs.limbs_, rhs.limbs_);
    if (!lhs.is_negative_)
        return mag_cmp;

    if (mag_cmp == std::strong_ordering::less)
        return std::strong_ordering::greater;
    if (mag_cmp == std::strong_ordering::greater)
        return std::strong_ordering::less;
    return std::strong_ordering::equal;
}

bool operator==(const BigInt& lhs, std::int64_t rhs)
{
    return (lhs <=> BigInt(rhs)) == std::strong_ordering::equal;
}

std::strong_ordering operator<=>(const BigInt& lhs, std::int64_t rhs)
{
    return lhs <=> BigInt(rhs);
}

} // namespace slang::bigint
