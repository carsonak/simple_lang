/// @file
/// @brief Signed and unsigned base-2^64 BigInt addition and subtraction with SVO fast paths.

#include "bigint_internal.hpp"

#include <algorithm>

namespace slang::bigint {

std::vector<std::uint64_t> LimbOps::add_abs(std::span<const std::uint64_t> a,
                                            std::span<const std::uint64_t> b)
{
    const std::size_t n = std::max(a.size(), b.size());
    std::vector<std::uint64_t> out;
    out.reserve(n + 1);

    u128 carry = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const u128 av = (i < a.size()) ? a[i] : 0ULL;
        const u128 bv = (i < b.size()) ? b[i] : 0ULL;
        const u128 sum = av + bv + carry;
        out.push_back(static_cast<std::uint64_t>(sum));
        carry = sum >> 64U;
    }
    if (carry > 0)
        out.push_back(static_cast<std::uint64_t>(carry));
    trim(out);
    return out;
}

std::vector<std::uint64_t> LimbOps::sub_abs(std::span<const std::uint64_t> a,
                                            std::span<const std::uint64_t> b)
{
    std::vector<std::uint64_t> out;
    out.reserve(a.size());

    std::uint64_t borrow = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const std::uint64_t av = a[i];
        const std::uint64_t bv = (i < b.size()) ? b[i] : 0ULL;
        const u128 sub = static_cast<u128>(bv) + borrow;
        if (static_cast<u128>(av) < sub) {
            out.push_back(static_cast<std::uint64_t>(
                (u128{1} << 64U) + av - sub));
            borrow = 1;
        } else {
            out.push_back(static_cast<std::uint64_t>(av - sub));
            borrow = 0;
        }
    }
    trim(out);
    return out;
}

void LimbOps::add_small_inplace(std::vector<std::uint64_t>& limbs,
                                std::uint64_t rhs)
{
    u128 carry = rhs;
    for (std::size_t i = 0; i < limbs.size() && carry > 0; ++i) {
        const u128 sum = static_cast<u128>(limbs[i]) + carry;
        limbs[i] = static_cast<std::uint64_t>(sum);
        carry = sum >> 64U;
    }
    if (carry > 0)
        limbs.push_back(static_cast<std::uint64_t>(carry));
    trim(limbs);
}

BigInt& BigInt::operator+=(const BigInt& rhs)
{
    // Inline SVO fast path when both operands fit in 1 limb and share sign.
    if (is_inline_ && rhs.is_inline_ && is_negative_ == rhs.is_negative_) {
        const u128 sum = static_cast<u128>(inline_limb_) + rhs.inline_limb_;
        if ((sum >> 64U) == 0) {
            inline_limb_ = static_cast<std::uint64_t>(sum);
            if (inline_limb_ == 0U)
                is_negative_ = false;
            return *this;
        }
    }
    *this = *this + rhs;
    return *this;
}

BigInt& BigInt::operator-=(const BigInt& rhs)
{
    *this = *this - rhs;
    return *this;
}

BigInt operator+(const BigInt& lhs, const BigInt& rhs)
{
    if (lhs.is_inline_ && rhs.is_inline_) {
        if (lhs.is_negative_ == rhs.is_negative_) {
            const u128 sum =
                static_cast<u128>(lhs.inline_limb_) + rhs.inline_limb_;
            if ((sum >> 64U) == 0) {
                BigInt out = BigInt::from_u64(static_cast<std::uint64_t>(sum));
                out.is_negative_ = (out.inline_limb_ != 0U) && lhs.is_negative_;
                return out;
            }
            return BigInt(std::vector<std::uint64_t>{
                              static_cast<std::uint64_t>(sum),
                              static_cast<std::uint64_t>(sum >> 64U)},
                          lhs.is_negative_);
        }
        if (lhs.inline_limb_ == rhs.inline_limb_)
            return BigInt{};
        if (lhs.inline_limb_ > rhs.inline_limb_) {
            BigInt out = BigInt::from_u64(lhs.inline_limb_ - rhs.inline_limb_);
            out.is_negative_ = lhs.is_negative_;
            return out;
        }
        BigInt out = BigInt::from_u64(rhs.inline_limb_ - lhs.inline_limb_);
        out.is_negative_ = rhs.is_negative_;
        return out;
    }

    const auto a = lhs.limbs_span();
    const auto b = rhs.limbs_span();
    if (lhs.is_negative_ == rhs.is_negative_)
        return BigInt(LimbOps::add_abs(a, b), lhs.is_negative_);

    const auto cmp = LimbOps::compare_abs(a, b);
    if (cmp == std::strong_ordering::equal)
        return BigInt{};
    if (cmp == std::strong_ordering::greater)
        return BigInt(LimbOps::sub_abs(a, b), lhs.is_negative_);
    return BigInt(LimbOps::sub_abs(b, a), rhs.is_negative_);
}

BigInt operator-(const BigInt& lhs, const BigInt& rhs)
{
    const auto a = lhs.limbs_span();
    const auto b = rhs.limbs_span();
    if (lhs.is_negative_ != rhs.is_negative_)
        return BigInt(LimbOps::add_abs(a, b), lhs.is_negative_);

    const auto cmp = LimbOps::compare_abs(a, b);
    if (cmp == std::strong_ordering::equal)
        return BigInt{};
    if (cmp == std::strong_ordering::greater)
        return BigInt(LimbOps::sub_abs(a, b), lhs.is_negative_);
    return BigInt(LimbOps::sub_abs(b, a), !lhs.is_negative_);
}

} // namespace slang::bigint
