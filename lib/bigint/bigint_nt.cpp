/// @file
/// @brief Number-theory utilities for BigInt: `gcd`, `lcm`, `isqrt`, `ilog`, `pow_mod`, `mod_inv`.

#include "bigint_internal.hpp"

#include <utility>

namespace slang::bigint {

BigInt BigInt::gcd(const BigInt& a, const BigInt& b)
{
    BigInt x = a.abs();
    BigInt y = b.abs();
    while (!y.is_zero()) {
        auto r = x.checked_mod(y);
        x = std::move(y);
        y = std::move(*r);
    }
    return x;
}

BigInt BigInt::lcm(const BigInt& a, const BigInt& b)
{
    if (a.is_zero() || b.is_zero())
        return BigInt{};
    const BigInt g = gcd(a, b);
    return (a.abs().checked_div(g).value()) * b.abs();
}

std::expected<BigInt, BigIntError> BigInt::checked_isqrt() const
{
    if (is_negative_)
        return std::unexpected(BigIntError::DomainError);
    if (is_zero())
        return BigInt{};

    // Integer Newton's method: starting strictly above sqrt(n) at 2^ceil(bits/2)
    // guarantees monotonic convergence to exact floor(sqrt(n)).
    const std::size_t shift = (bit_length() + 1U) / 2U;
    BigInt x = BigInt(1) << shift;
    while (true) {
        const BigInt q = checked_div(x).value();
        const BigInt next = (x + q) >> 1U;
        if (next >= x)
            return x;
        x = next;
    }
}

std::expected<std::size_t, BigIntError> BigInt::checked_ilog2() const noexcept
{
    if (is_zero() || is_negative_)
        return std::unexpected(BigIntError::DomainError);
    return bit_length() - 1U;
}

std::expected<std::size_t, BigIntError> BigInt::checked_ilog10() const
{
    return checked_ilog(BigInt(10));
}

std::expected<std::size_t, BigIntError>
BigInt::checked_ilog(const BigInt& base) const
{
    if (is_zero() || is_negative_ || base < 2)
        return std::unexpected(BigIntError::DomainError);
    if (*this < base)
        return std::size_t{0};

    // Repeated squaring finds upper bracket `base^(2^k) > *this`, then binary-refines.
    std::vector<BigInt> powers;
    powers.push_back(base);
    while (true) {
        BigInt sq = powers.back() * powers.back();
        if (sq > *this)
            break;
        powers.push_back(std::move(sq));
    }

    std::size_t exp = 0;
    BigInt acc(1);
    for (std::size_t i = powers.size(); i > 0; --i) {
        const std::size_t bit = i - 1U;
        BigInt candidate = acc * powers[bit];
        if (candidate <= *this) {
            acc = std::move(candidate);
            exp += (std::size_t{1} << bit);
        }
    }
    return exp;
}

std::expected<BigInt, BigIntError>
BigInt::checked_pow_mod(const BigInt& exponent, const BigInt& modulus) const
{
    if (exponent.is_negative())
        return std::unexpected(BigIntError::NegativeExponent);
    if (modulus.is_zero())
        return std::unexpected(BigIntError::DivisionByZero);

    const BigInt m = modulus.abs();
    if (m == 1)
        return BigInt{};

    BigInt base = checked_divmod_floor(m)->remainder;
    BigInt acc(1);
    BigInt exp = exponent;

    while (!exp.is_zero()) {
        if (exp.is_odd())
            acc = (acc * base).checked_mod(m).value();
        base = (base * base).checked_mod(m).value();
        exp = exp >> 1U;
    }
    return acc;
}

std::expected<BigInt, BigIntError>
BigInt::checked_mod_inv(const BigInt& modulus) const
{
    if (modulus <= 1)
        return std::unexpected(BigIntError::DomainError);

    // Textbook extended Euclidean algorithm finding `t` with `(this * t) % m == 1`.
    BigInt old_r = checked_divmod_floor(modulus)->remainder;
    BigInt r = modulus;
    BigInt old_s(1);
    BigInt s(0);

    while (!r.is_zero()) {
        auto dm = old_r.checked_divmod(r).value();
        old_r = std::move(r);
        r = std::move(dm.remainder);

        BigInt next_s = old_s - dm.quotient * s;
        old_s = std::move(s);
        s = std::move(next_s);
    }

    if (old_r != 1)
        return std::unexpected(BigIntError::DomainError);

    return old_s.checked_divmod_floor(modulus)->remainder;
}

} // namespace slang::bigint
