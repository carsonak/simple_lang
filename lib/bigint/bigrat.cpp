/// @file
/// @brief Implementation of exact arbitrary-precision rational (`slang::BigRat`).

#include "slang/bigint/bigrat.hpp"

#include <utility>

namespace slang::bigint {

BigRat::BigRat() noexcept : num_(0), den_(1) {}

BigRat::BigRat(BigInt value) : num_(std::move(value)), den_(1) {}

BigRat::BigRat(std::int64_t value) : num_(value), den_(1) {}

BigRat::BigRat(BigInt num, BigInt den)
    : num_(std::move(num)), den_(std::move(den))
{
    normalize();
}

void BigRat::normalize()
{
    if (num_.is_zero()) {
        den_ = BigInt(1);
        return;
    }
    if (den_.is_negative()) {
        num_ = -num_;
        den_ = -den_;
    }
    const BigInt g = BigInt::gcd(num_, den_);
    if (g > 1) {
        num_ = num_.checked_div(g).value();
        den_ = den_.checked_div(g).value();
    }
}

std::expected<BigRat, BigIntError> BigRat::make(BigInt num, BigInt den)
{
    if (den.is_zero())
        return std::unexpected(BigIntError::DivisionByZero);
    return BigRat(std::move(num), std::move(den));
}

std::expected<BigRat, BigIntError> BigRat::parse(std::string_view text)
{
    if (text.empty())
        return std::unexpected(BigIntError::InvalidFormat);

    // Fraction syntax `p/q`
    if (const std::size_t slash = text.find('/'); slash != std::string_view::npos) {
        auto p = BigInt::parse(text.substr(0, slash));
        auto q = BigInt::parse(text.substr(slash + 1));
        if (!p || !q)
            return std::unexpected(BigIntError::InvalidFormat);
        return make(std::move(*p), std::move(*q));
    }

    // Exact decimal syntax `[-]int.frac` -> `(int * 10^k + frac) / 10^k`
    if (const std::size_t dot = text.find('.'); dot != std::string_view::npos) {
        bool neg = false;
        std::string_view sv = text;
        if (sv.front() == '-' || sv.front() == '+') {
            neg = (sv.front() == '-');
            sv.remove_prefix(1);
        }
        const std::size_t rel_dot = sv.find('.');
        const std::string_view int_part = sv.substr(0, rel_dot);
        const std::string_view frac_part = sv.substr(rel_dot + 1);
        if (int_part.empty() || frac_part.empty() ||
            frac_part.find('.') != std::string_view::npos) {
            return std::unexpected(BigIntError::InvalidFormat);
        }
        std::string combined;
        combined.reserve(int_part.size() + frac_part.size());
        combined.append(int_part);
        combined.append(frac_part);
        auto num = BigInt::parse(combined);
        if (!num)
            return std::unexpected(BigIntError::InvalidFormat);
        if (neg)
            *num = -(*num);
        auto den =
            BigInt(10).checked_pow(static_cast<std::int64_t>(frac_part.size()));
        return make(std::move(*num), std::move(*den));
    }

    auto whole = BigInt::parse(text);
    if (!whole)
        return std::unexpected(whole.error());
    return BigRat(std::move(*whole));
}

std::string BigRat::to_string() const
{
    if (den_ == 1)
        return num_.to_string();
    return num_.to_string() + "/" + den_.to_string();
}

double BigRat::to_double() const noexcept
{
    if (num_.is_zero())
        return 0.0;
    return num_.to_double() / den_.to_double();
}

BigRat BigRat::abs() const
{
    BigRat copy = *this;
    copy.num_ = copy.num_.abs();
    return copy;
}

BigRat BigRat::operator-() const
{
    BigRat copy = *this;
    copy.num_ = -copy.num_;
    return copy;
}

std::expected<BigRat, BigIntError> BigRat::reciprocal() const
{
    if (num_.is_zero())
        return std::unexpected(BigIntError::DivisionByZero);
    return make(den_, num_);
}

BigInt BigRat::floor() const
{
    return num_.checked_divmod_floor(den_)->quotient;
}

BigInt BigRat::ceil() const
{
    auto dm = num_.checked_divmod(den_).value();
    if (!dm.remainder.is_zero() && !dm.remainder.is_negative())
        return dm.quotient + BigInt(1);
    return dm.quotient;
}

BigInt BigRat::trunc() const
{
    return num_.checked_div(den_).value();
}

BigRat operator+(const BigRat& lhs, const BigRat& rhs)
{
    return BigRat(lhs.num_ * rhs.den_ + rhs.num_ * lhs.den_,
                  lhs.den_ * rhs.den_);
}

BigRat operator-(const BigRat& lhs, const BigRat& rhs)
{
    return BigRat(lhs.num_ * rhs.den_ - rhs.num_ * lhs.den_,
                  lhs.den_ * rhs.den_);
}

BigRat operator*(const BigRat& lhs, const BigRat& rhs)
{
    return BigRat(lhs.num_ * rhs.num_, lhs.den_ * rhs.den_);
}

std::expected<BigRat, BigIntError> BigRat::checked_div(const BigRat& rhs) const
{
    if (rhs.is_zero())
        return std::unexpected(BigIntError::DivisionByZero);
    return BigRat(num_ * rhs.den_, den_ * rhs.num_);
}

std::expected<BigRat, BigIntError> BigRat::checked_pow(std::int64_t exponent) const
{
    if (exponent == 0)
        return BigRat(1);
    if (exponent < 0) {
        if (num_.is_zero())
            return std::unexpected(BigIntError::DivisionByZero);
        auto inv = reciprocal();
        if (!inv)
            return std::unexpected(inv.error());
        return inv->checked_pow(-exponent);
    }
    auto p = num_.checked_pow(exponent);
    auto q = den_.checked_pow(exponent);
    return BigRat(std::move(*p), std::move(*q));
}

bool operator==(const BigRat& lhs, const BigRat& rhs) noexcept
{
    return lhs.num_ == rhs.num_ && lhs.den_ == rhs.den_;
}

std::strong_ordering operator<=>(const BigRat& lhs, const BigRat& rhs)
{
    return (lhs.num_ * rhs.den_) <=> (rhs.num_ * lhs.den_);
}

} // namespace slang::bigint
