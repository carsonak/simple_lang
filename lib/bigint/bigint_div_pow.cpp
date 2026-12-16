/// @file
/// @brief Base-2^64 Knuth Algorithm D, Burnikel-Ziegler recursive division, and binary exponentiation.

#include "bigint_internal.hpp"

#include <algorithm>
#include <bit>
#include <limits>

namespace slang::bigint {

namespace {

/// @brief Extracts slice `[lo, lo + len)` from @p src, zero-padding past the end.
/// @param src Source little-endian limbs.
/// @param lo Starting limb index.
/// @param len Number of limbs to copy.
/// @return Trimmed limb vector representing the extracted slice.
std::vector<std::uint64_t> slice_limbs(std::span<const std::uint64_t> src,
                                       std::size_t lo, std::size_t len)
{
    if (lo >= src.size() || len == 0)
        return {0ULL};
    const std::size_t take = std::min(len, src.size() - lo);
    std::vector<std::uint64_t> out(src.begin() + static_cast<std::ptrdiff_t>(lo),
                                   src.begin() + static_cast<std::ptrdiff_t>(lo + take));
    LimbOps::trim(out);
    return out;
}

/// @brief Computes `(a << (shift_limbs * 64)) + b` for non-negative limb vectors.
/// @param a High limbs.
/// @param shift_limbs Number of 64-bit limbs to shift @p a left.
/// @param b Low limbs added at offset 0.
/// @return Normalized combined limb vector.
std::vector<std::uint64_t> shift_add(std::span<const std::uint64_t> a,
                                     std::size_t shift_limbs,
                                     std::span<const std::uint64_t> b)
{
    const bool a_zero = (a.size() == 1 && a[0] == 0ULL);
    if (a_zero)
        return std::vector<std::uint64_t>(b.begin(), b.end());

    std::vector<std::uint64_t> shifted(shift_limbs + a.size(), 0ULL);
    std::copy(a.begin(), a.end(),
              shifted.begin() + static_cast<std::ptrdiff_t>(shift_limbs));
    return LimbOps::add_abs(shifted, b);
}

std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
bz_div_2n_1n(std::span<const std::uint64_t> a,
             std::span<const std::uint64_t> b, std::size_t n);

/// @brief Burnikel-Ziegler Algorithm 2: divides a `3*h`-limb dividend by a normalized `2*h`-limb divisor.
/// @param a123 Dividend (`[a1, a2, a3]` with `[a1, a2] < b`).
/// @param b Normalized divisor of `2*h` limbs (`b[2*h - 1] >= 2^63`).
/// @param h Half-divisor limb count.
/// @return Pair `{quotient, remainder}` where `0 <= remainder < b`.
std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
bz_div_3n_2n(std::span<const std::uint64_t> a123,
             std::span<const std::uint64_t> b, std::size_t h)
{
    auto a3 = slice_limbs(a123, 0, h);
    auto a2 = slice_limbs(a123, h, h);
    auto a1 = slice_limbs(a123, 2 * h, h);
    auto a12 = slice_limbs(a123, h, 2 * h);

    auto b2 = slice_limbs(b, 0, h);
    auto b1 = slice_limbs(b, h, h);

    std::vector<std::uint64_t> q;
    std::vector<std::uint64_t> r1;
    if (LimbOps::compare_abs(a1, b1) == std::strong_ordering::less) {
        std::tie(q, r1) = bz_div_2n_1n(a12, b1, h);
    } else {
        // When a1 == b1, quotient estimate is B^h - 1 and remainder is a2 + b1.
        q.assign(h, std::numeric_limits<std::uint64_t>::max());
        r1 = LimbOps::add_abs(a2, b1);
    }

    // D = q * b2 computed via Karatsuba multiplication.
    std::vector<std::uint64_t> d = LimbOps::mul_karatsuba(q, b2);
    // R = r1 * B^h + a3 - D, adding back B at most twice if R < D.
    std::vector<std::uint64_t> r = shift_add(r1, h, a3);
    while (LimbOps::compare_abs(r, d) == std::strong_ordering::less) {
        static constexpr std::uint64_t kOne = 1ULL;
        q = LimbOps::sub_abs(q, std::span<const std::uint64_t>(&kOne, 1));
        r = LimbOps::add_abs(r, b);
    }
    r = LimbOps::sub_abs(r, d);
    LimbOps::trim(q);
    LimbOps::trim(r);
    return {std::move(q), std::move(r)};
}

/// @brief Burnikel-Ziegler Algorithm 1: divides a `2*n`-limb dividend by a normalized `n`-limb divisor.
/// @param a Dividend satisfying `a < b * B^n`.
/// @param b Normalized divisor of `n` limbs (`b[n - 1] >= 2^63`).
/// @param n Divisor limb count.
/// @return Pair `{quotient, remainder}`.
std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
bz_div_2n_1n(std::span<const std::uint64_t> a,
             std::span<const std::uint64_t> b, std::size_t n)
{
    if ((n & 1U) != 0U || n <= kBurnikelZieglerThreshold)
        return LimbOps::divmod_knuth(a, b);

    const std::size_t h = n / 2;
    auto a4 = slice_limbs(a, 0, h);
    auto a123 = slice_limbs(a, h, 3 * h);

    auto [q1, r1] = bz_div_3n_2n(a123, b, h);
    auto r1_a4 = shift_add(r1, h, a4);
    auto [q2, r] = bz_div_3n_2n(r1_a4, b, h);

    auto q = shift_add(q1, h, q2);
    LimbOps::trim(q);
    LimbOps::trim(r);
    return {std::move(q), std::move(r)};
}

} // namespace

std::pair<std::vector<std::uint64_t>, std::uint64_t>
LimbOps::divmod_small(std::span<const std::uint64_t> a, std::uint64_t d)
{
    std::vector<std::uint64_t> q(a.size(), 0ULL);
    u128 rem = 0;

    for (std::size_t i = a.size(); i > 0; --i) {
        const u128 cur = (rem << 64U) | a[i - 1];
        q[i - 1] = static_cast<std::uint64_t>(cur / d);
        rem = cur % d;
    }

    trim(q);
    return {std::move(q), static_cast<std::uint64_t>(rem)};
}

std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
LimbOps::divmod_knuth(std::span<const std::uint64_t> u_in,
                      std::span<const std::uint64_t> v_in)
{
    if (compare_abs(u_in, v_in) == std::strong_ordering::less) {
        return {std::vector<std::uint64_t>{0ULL},
                std::vector<std::uint64_t>(u_in.begin(), u_in.end())};
    }

    if (v_in.size() == 1) {
        auto [q, r] = divmod_small(u_in, v_in[0]);
        return {std::move(q), std::vector<std::uint64_t>{r}};
    }

    // Knuth Algorithm D over base 2^64:
    // Bit-shift both operands left by `shift = countl_zero(v_in.back())` so
    // `v[n - 1] >= 2^63`, guaranteeing trial digit `qhat` overshoots by at most 2.
    const std::size_t n = v_in.size();
    const std::size_t m = u_in.size() - n;
    const unsigned shift = static_cast<unsigned>(std::countl_zero(v_in.back()));

    std::vector<std::uint64_t> u = shl_bits(u_in, shift);
    std::vector<std::uint64_t> v = shl_bits(v_in, shift);
    u.resize(m + n + 1, 0ULL);

    const std::uint64_t v1 = v[n - 1];
    const std::uint64_t v2 = v[n - 2];
    std::vector<std::uint64_t> q(m + 1, 0ULL);

    for (std::size_t step = m + 1; step > 0; --step) {
        const std::size_t j = step - 1;
        const u128 u2 = (static_cast<u128>(u[j + n]) << 64U) | u[j + n - 1];
        const std::uint64_t u0 = u[j + n - 2];

        u128 qhat = u2 / v1;
        u128 rhat = u2 % v1;

        constexpr u128 kLimbBase = u128{1} << 64U;
        while (qhat >= kLimbBase ||
               (rhat < kLimbBase &&
                qhat * v2 > ((rhat << 64U) | static_cast<u128>(u0)))) {
            --qhat;
            rhat += v1;
        }

        // Multiply and subtract `qhat * v` from `u[j .. j + n]`.
        const std::uint64_t qd = static_cast<std::uint64_t>(qhat);
        u128 borrow = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const u128 p = static_cast<u128>(qd) * v[i];
            const std::uint64_t p_lo = static_cast<std::uint64_t>(p);
            const u128 p_hi = p >> 64U;

            const u128 sub = static_cast<u128>(p_lo) + borrow;
            if (static_cast<u128>(u[j + i]) < sub) {
                const u128 diff =
                    (static_cast<u128>(u[j + i]) + kLimbBase) -
                    (sub & (kLimbBase - 1U));
                u[j + i] = static_cast<std::uint64_t>(diff);
                borrow = p_hi + (sub >> 64U) + (diff < kLimbBase ? 1U : 0U);
            } else {
                u[j + i] = static_cast<std::uint64_t>(u[j + i] - sub);
                borrow = p_hi;
            }
        }

        if (static_cast<u128>(u[j + n]) < borrow) {
            // Rare add-back step (probability <= 2 / 2^64).
            --qhat;
            u128 carry = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const u128 sum = static_cast<u128>(u[j + i]) + v[i] + carry;
                u[j + i] = static_cast<std::uint64_t>(sum);
                carry = sum >> 64U;
            }
            u[j + n] = static_cast<std::uint64_t>(
                static_cast<u128>(u[j + n]) - borrow + carry);
        } else {
            u[j + n] = static_cast<std::uint64_t>(u[j + n] - borrow);
        }

        q[j] = static_cast<std::uint64_t>(qhat);
    }

    u.resize(n);
    std::vector<std::uint64_t> rem = shr_bits(u, shift);
    trim(q);
    trim(rem);
    return {std::move(q), std::move(rem)};
}

std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
LimbOps::divmod_bz(std::span<const std::uint64_t> u_in,
                   std::span<const std::uint64_t> v_in)
{
    if (compare_abs(u_in, v_in) == std::strong_ordering::less) {
        return {std::vector<std::uint64_t>{0ULL},
                std::vector<std::uint64_t>(u_in.begin(), u_in.end())};
    }

    // Choose power-of-two split factor `m` so `n = j * m >= s` divides evenly down
    // to base case `j <= kBurnikelZieglerThreshold`.
    const std::size_t s = v_in.size();
    std::size_t m = 1;
    while (m * kBurnikelZieglerThreshold < s)
        m <<= 1U;
    const std::size_t j = (s + m - 1U) / m;
    const std::size_t n = j * m;

    // Normalize divisor `B` to exact `n` limbs with MSB = 1 via bit shift `sigma`.
    const std::size_t sigma =
        (n - s) * 64U + static_cast<std::size_t>(std::countl_zero(v_in.back()));
    std::vector<std::uint64_t> b = shl_bits(v_in, sigma);
    std::vector<std::uint64_t> a = shl_bits(u_in, sigma);

    // Split `a` into `t >= 2` blocks of `n` limbs with top block strictly `< b`.
    std::size_t t = std::max<std::size_t>(2, (a.size() + n - 1U) / n);
    if (compare_abs(slice_limbs(a, (t - 1U) * n, n), b) !=
        std::strong_ordering::less) {
        ++t;
    }

    std::vector<std::uint64_t> z = slice_limbs(a, (t - 1U) * n, n);
    std::vector<std::uint64_t> q(t * n, 0ULL);

    for (std::size_t i = t - 1U; i > 0; --i) {
        const std::size_t block_idx = i - 1U;
        auto ai = slice_limbs(a, block_idx * n, n);
        auto zi = shift_add(z, n, ai);
        auto [qi, next_z] = bz_div_2n_1n(zi, b, n);
        for (std::size_t k = 0; k < qi.size(); ++k)
            q[block_idx * n + k] = qi[k];
        z = std::move(next_z);
    }

    std::vector<std::uint64_t> rem = shr_bits(z, sigma);
    trim(q);
    trim(rem);
    return {std::move(q), std::move(rem)};
}

std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
LimbOps::divmod_abs(std::span<const std::uint64_t> u_in,
                    std::span<const std::uint64_t> v_in)
{
    if (compare_abs(u_in, v_in) == std::strong_ordering::less) {
        return {std::vector<std::uint64_t>{0ULL},
                std::vector<std::uint64_t>(u_in.begin(), u_in.end())};
    }
    if (v_in.size() == 1) {
        auto [q, r] = divmod_small(u_in, v_in[0]);
        return {std::move(q), std::vector<std::uint64_t>{r}};
    }
    if (v_in.size() >= kBurnikelZieglerThreshold &&
        u_in.size() - v_in.size() >= kBurnikelZieglerThreshold / 2) {
        return divmod_bz(u_in, v_in);
    }
    return divmod_knuth(u_in, v_in);
}

std::expected<DivModResult, BigIntError>
BigInt::checked_divmod(const BigInt& divisor) const
{
    if (divisor.is_zero())
        return std::unexpected(BigIntError::DivisionByZero);
    if (is_zero())
        return DivModResult{BigInt{}, BigInt{}};

    if (is_inline_ && divisor.is_inline_) {
        const std::uint64_t q = inline_limb_ / divisor.inline_limb_;
        const std::uint64_t r = inline_limb_ % divisor.inline_limb_;
        BigInt qv = BigInt::from_u64(q);
        qv.is_negative_ = (q != 0U) && (is_negative_ != divisor.is_negative_);
        BigInt rv = BigInt::from_u64(r);
        rv.is_negative_ = (r != 0U) && is_negative_;
        return DivModResult{.quotient = std::move(qv),
                            .remainder = std::move(rv)};
    }

    auto [q_limbs, r_limbs] =
        LimbOps::divmod_abs(limbs_span(), divisor.limbs_span());
    return DivModResult{
        .quotient = BigInt(std::move(q_limbs),
                           is_negative_ != divisor.is_negative_),
        .remainder = BigInt(std::move(r_limbs), is_negative_),
    };
}

std::expected<DivModResult, BigIntError>
BigInt::checked_divmod_floor(const BigInt& divisor) const
{
    auto trunc = checked_divmod(divisor);
    if (!trunc)
        return trunc;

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

std::expected<BigInt, BigIntError>
BigInt::checked_pow(const BigInt& exponent, std::int64_t max_bits) const
{
    if (exponent.is_negative())
        return std::unexpected(BigIntError::NegativeExponent);
    if (bit_length() <= 1) {
        const bool is_base =
            !exponent.is_zero() && (!is_negative() || exponent.is_odd());
        return is_base ? *this : BigInt(1);
    }
    // The result has more than `exponent * (bit_length() - 1)` bits.
    const BigInt bits =
        exponent * BigInt(static_cast<std::int64_t>(bit_length() - 1));
    if (bits > BigInt(max_bits))
        return std::unexpected(BigIntError::Overflow);
    return checked_pow(exponent.to_i64().value_or(0));
}

} // namespace slang::bigint
