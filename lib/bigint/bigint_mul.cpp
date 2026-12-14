/// @file
/// @brief Base-2^64 schoolbook and Karatsuba multiplication for BigInt limbs.

#include "bigint_internal.hpp"

#include <algorithm>

namespace slang::bigint {

std::vector<std::uint64_t> LimbOps::mul_small(std::span<const std::uint64_t> a,
                                              std::uint64_t rhs)
{
    if (rhs == 0ULL || (a.size() == 1 && a[0] == 0ULL))
        return {0ULL};

    std::vector<std::uint64_t> out;
    out.reserve(a.size() + 1);
    u128 carry = 0;

    for (std::uint64_t limb : a) {
        const u128 prod = static_cast<u128>(limb) * rhs + carry;
        out.push_back(static_cast<std::uint64_t>(prod));
        carry = prod >> 64U;
    }
    if (carry > 0)
        out.push_back(static_cast<std::uint64_t>(carry));
    trim(out);
    return out;
}

std::vector<std::uint64_t>
LimbOps::mul_schoolbook(std::span<const std::uint64_t> a,
                        std::span<const std::uint64_t> b)
{
    std::vector<std::uint64_t> out(a.size() + b.size(), 0ULL);
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i] == 0ULL)
            continue;
        u128 carry = 0;
        for (std::size_t j = 0; j < b.size(); ++j) {
            // Maximum intermediate: (2^64-1)^2 + 2*(2^64-1) = 2^128 - 1 (fits u128 exactly).
            const u128 cur = static_cast<u128>(out[i + j]) +
                             static_cast<u128>(a[i]) * b[j] + carry;
            out[i + j] = static_cast<std::uint64_t>(cur);
            carry = cur >> 64U;
        }
        out[i + b.size()] += static_cast<std::uint64_t>(carry);
    }
    trim(out);
    return out;
}

std::vector<std::uint64_t>
LimbOps::mul_karatsuba(std::span<const std::uint64_t> a,
                       std::span<const std::uint64_t> b)
{
    if (a.size() < kKaratsubaThreshold || b.size() < kKaratsubaThreshold)
        return mul_schoolbook(a, b);

    // Split a = a_hi*B^half + a_lo, b = b_hi*B^half + b_lo and compute:
    // a*b = z2*B^(2*half) + ((a_lo+a_hi)*(b_lo+b_hi) - z2 - z0)*B^half + z0.
    const std::size_t half = std::max(a.size(), b.size()) / 2;
    const std::size_t a_split = std::min(half, a.size());
    const std::size_t b_split = std::min(half, b.size());

    const auto a_lo = a.subspan(0, a_split);
    const auto a_hi = a.subspan(a_split);
    const auto b_lo = b.subspan(0, b_split);
    const auto b_hi = b.subspan(b_split);

    std::vector<std::uint64_t> z0 = mul_karatsuba(a_lo, b_lo);
    std::vector<std::uint64_t> z2 =
        (a_hi.empty() || b_hi.empty()) ? std::vector<std::uint64_t>{0ULL}
                                       : mul_karatsuba(a_hi, b_hi);

    std::vector<std::uint64_t> a_sum = add_abs(a_lo, a_hi);
    std::vector<std::uint64_t> b_sum = add_abs(b_lo, b_hi);
    std::vector<std::uint64_t> z1 = mul_karatsuba(a_sum, b_sum);
    z1 = sub_abs(z1, z2);
    z1 = sub_abs(z1, z0);

    std::vector<std::uint64_t> out(
        std::max({z0.size(), z1.size() + half, z2.size() + (2 * half)}) + 1,
        0ULL);

    auto add_shifted = [&out](const std::vector<std::uint64_t>& src,
                              std::size_t shift) {
        u128 carry = 0;
        for (std::size_t i = 0; i < src.size() || carry > 0; ++i) {
            const u128 sv = (i < src.size()) ? src[i] : 0ULL;
            const u128 sum = static_cast<u128>(out[shift + i]) + sv + carry;
            out[shift + i] = static_cast<std::uint64_t>(sum);
            carry = sum >> 64U;
        }
    };

    add_shifted(z0, 0);
    add_shifted(z1, half);
    add_shifted(z2, 2 * half);
    trim(out);
    return out;
}

BigInt& BigInt::operator*=(const BigInt& rhs)
{
    *this = *this * rhs;
    return *this;
}

BigInt operator*(const BigInt& lhs, const BigInt& rhs)
{
    if (lhs.is_zero() || rhs.is_zero())
        return BigInt{};

    // Inline 1-limb SVO fast path.
    if (lhs.is_inline_ && rhs.is_inline_) {
        const u128 prod =
            static_cast<u128>(lhs.inline_limb_) * rhs.inline_limb_;
        const bool neg = lhs.is_negative_ != rhs.is_negative_;
        if ((prod >> 64U) == 0) {
            BigInt out = BigInt::from_u64(static_cast<std::uint64_t>(prod));
            out.is_negative_ = neg;
            return out;
        }
        return BigInt(std::vector<std::uint64_t>{
                          static_cast<std::uint64_t>(prod),
                          static_cast<std::uint64_t>(prod >> 64U)},
                      neg);
    }

    auto prod = LimbOps::mul_karatsuba(lhs.limbs_span(), rhs.limbs_span());
    return BigInt(std::move(prod), lhs.is_negative_ != rhs.is_negative_);
}

} // namespace slang::bigint
