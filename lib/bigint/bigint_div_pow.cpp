/// @file
/// @brief Knuth Algorithm D division (truncated & floored) and binary exponentiation.

#include "bigint_internal.hpp"

#include <algorithm>

namespace slang::bigint {

std::pair<std::vector<std::uint32_t>, std::uint32_t>
LimbOps::divmod_small(std::span<const std::uint32_t> a, std::uint32_t d)
{
    std::vector<std::uint32_t> q(a.size(), 0U);
    std::uint64_t rem = 0;

    for (std::size_t i = a.size(); i > 0; --i) {
        const std::uint64_t cur = rem * kBase + a[i - 1];
        q[i - 1] = static_cast<std::uint32_t>(cur / d);
        rem = cur % d;
    }

    trim(q);
    return {std::move(q), static_cast<std::uint32_t>(rem)};
}

std::pair<std::vector<std::uint32_t>, std::vector<std::uint32_t>>
LimbOps::divmod_abs(std::span<const std::uint32_t> u_in,
                    std::span<const std::uint32_t> v_in)
{
    if (compare_abs(u_in, v_in) == std::strong_ordering::less) {
        return {std::vector<std::uint32_t>{0U},
                std::vector<std::uint32_t>(u_in.begin(), u_in.end())};
    }

    if (v_in.size() == 1) {
        auto [q, r] = divmod_small(u_in, v_in[0]);
        return {std::move(q), std::vector<std::uint32_t>{r}};
    }

    // Knuth Algorithm D over base kBase = 10^9:
    // Scale both operands by `norm` so the divisor's top limb is >= kBase / 2,
    // guaranteeing the 2-limb quotient estimate `qhat` is at most 2 above the true digit.
    const std::size_t n = v_in.size();
    const std::size_t m = u_in.size() - n;
    const std::uint32_t norm = kBase / (v_in.back() + 1U);

    std::vector<std::uint32_t> u = mul_small(u_in, norm);
    std::vector<std::uint32_t> v = mul_small(v_in, norm);
    u.resize(m + n + 1, 0U);

    const std::uint64_t v1 = v[n - 1];
    const std::uint64_t v2 = v[n - 2];
    std::vector<std::uint32_t> q(m + 1, 0U);

    for (std::size_t step = m + 1; step > 0; --step) {
        const std::size_t j = step - 1;
        const std::uint64_t u2 =
            static_cast<std::uint64_t>(u[j + n]) * kBase + u[j + n - 1];
        const std::uint64_t u0 = u[j + n - 2];

        std::uint64_t qhat = u2 / v1;
        std::uint64_t rhat = u2 % v1;

        // Refine `qhat` using the second divisor limb; guard `rhat < kBase` so
        // `rhat * kBase + u0` stays strictly below 10^18 < UINT64_MAX.
        while (qhat >= kBase ||
               (rhat < kBase && qhat * v2 > rhat * kBase + u0)) {
            --qhat;
            rhat += v1;
        }

        // Multiply and subtract `qhat * v` from slice `u[j .. j + n]`.
        std::int64_t borrow = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint64_t p = qhat * v[i];
            const std::int64_t sub =
                static_cast<std::int64_t>(u[j + i]) -
                borrow -
                static_cast<std::int64_t>(p % kBase);
            const std::uint64_t carry_hi = p / kBase;
            if (sub < 0) {
                const std::int64_t k = (-sub + kBase - 1) / kBase;
                u[j + i] = static_cast<std::uint32_t>(sub + k * kBase);
                borrow = static_cast<std::int64_t>(carry_hi) + k;
            } else {
                u[j + i] = static_cast<std::uint32_t>(sub);
                borrow = static_cast<std::int64_t>(carry_hi);
            }
        }

        const std::int64_t last = static_cast<std::int64_t>(u[j + n]) - borrow;
        if (last < 0) {
            // Rare add-back step (probability <= 2 / kBase) when qhat overshot by 1.
            --qhat;
            std::uint64_t carry = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const std::uint64_t sum =
                    static_cast<std::uint64_t>(u[j + i]) + v[i] + carry;
                u[j + i] = static_cast<std::uint32_t>(sum % kBase);
                carry = sum / kBase;
            }
            u[j + n] = static_cast<std::uint32_t>(
                last + static_cast<std::int64_t>(carry));
        } else {
            u[j + n] = static_cast<std::uint32_t>(last);
        }

        q[j] = static_cast<std::uint32_t>(qhat);
    }

    // Unscale the remainder by `norm` to recover the exact original remainder.
    u.resize(n);
    auto [rem, zero_check] = divmod_small(u, norm);
    (void)zero_check;
    trim(q);
    trim(rem);
    return {std::move(q), std::move(rem)};
}

std::expected<DivModResult, BigIntError>
BigInt::checked_divmod(const BigInt& divisor) const
{
    if (divisor.is_zero())
        return std::unexpected(BigIntError::DivisionByZero);
    if (is_zero())
        return DivModResult{BigInt{}, BigInt{}};

    auto [q_limbs, r_limbs] = LimbOps::divmod_abs(limbs_, divisor.limbs_);
    return DivModResult{
        .quotient = BigInt(std::move(q_limbs), is_negative_ != divisor.is_negative_),
        .remainder = BigInt(std::move(r_limbs), is_negative_),
    };
}

std::expected<DivModResult, BigIntError>
BigInt::checked_divmod_floor(const BigInt& divisor) const
{
    auto trunc = checked_divmod(divisor);
    if (!trunc)
        return trunc;

    // Floor adjustment only applies to non-exact divisions with opposite signs.
    if (!trunc->remainder.is_zero() &&
        (is_negative_ != divisor.is_negative_)) {
        trunc->quotient -= BigInt(1);
        trunc->remainder += divisor;
    }
    return trunc;
}

std::expected<BigInt, BigIntError>
BigInt::checked_div(const BigInt& divisor) const
{
    auto dm = checked_divmod(divisor);
    if (!dm)
        return std::unexpected(dm.error());
    return std::move(dm->quotient);
}

std::expected<BigInt, BigIntError>
BigInt::checked_mod(const BigInt& divisor) const
{
    auto dm = checked_divmod(divisor);
    if (!dm)
        return std::unexpected(dm.error());
    return std::move(dm->remainder);
}

std::expected<BigInt, BigIntError>
BigInt::checked_pow(std::int64_t exponent) const
{
    if (exponent < 0)
        return std::unexpected(BigIntError::NegativeExponent);
    if (exponent == 0)
        return BigInt(1);
    if (is_zero())
        return BigInt{};

    // Standard right-to-left binary exponentiation by squaring.
    BigInt base = *this;
    BigInt acc(1);
    std::uint64_t exp = static_cast<std::uint64_t>(exponent);

    while (exp > 0) {
        if ((exp & 1ULL) != 0ULL)
            acc *= base;
        exp >>= 1U;
        if (exp > 0)
            base *= base;
    }
    return acc;
}

} // namespace slang::bigint
