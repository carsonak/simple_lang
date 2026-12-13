/// @file
/// @brief Signed and unsigned BigInt addition and subtraction.

#include "bigint_internal.hpp"

#include <algorithm>

namespace slang::bigint {

std::vector<std::uint32_t> LimbOps::add_abs(std::span<const std::uint32_t> a,
                                            std::span<const std::uint32_t> b)
{
    const std::size_t n = std::max(a.size(), b.size());
    std::vector<std::uint32_t> out;
    out.reserve(n + 1);

    std::uint64_t carry = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint64_t av = (i < a.size()) ? a[i] : 0U;
        const std::uint64_t bv = (i < b.size()) ? b[i] : 0U;
        const std::uint64_t sum = av + bv + carry;
        out.push_back(static_cast<std::uint32_t>(sum % kBase));
        carry = sum / kBase;
    }
    if (carry > 0)
        out.push_back(static_cast<std::uint32_t>(carry));
    trim(out);
    return out;
}

std::vector<std::uint32_t> LimbOps::sub_abs(std::span<const std::uint32_t> a,
                                            std::span<const std::uint32_t> b)
{
    std::vector<std::uint32_t> out;
    out.reserve(a.size());

    std::int64_t borrow = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        std::int64_t diff = static_cast<std::int64_t>(a[i]) - borrow;
        if (i < b.size())
            diff -= static_cast<std::int64_t>(b[i]);
        if (diff < 0) {
            diff += static_cast<std::int64_t>(kBase);
            borrow = 1;
        } else {
            borrow = 0;
        }
        out.push_back(static_cast<std::uint32_t>(diff));
    }
    trim(out);
    return out;
}

void LimbOps::add_small_inplace(std::vector<std::uint32_t>& limbs,
                                std::uint32_t rhs)
{
    std::uint64_t carry = rhs;
    for (std::size_t i = 0; i < limbs.size() && carry > 0; ++i) {
        const std::uint64_t sum = static_cast<std::uint64_t>(limbs[i]) + carry;
        limbs[i] = static_cast<std::uint32_t>(sum % kBase);
        carry = sum / kBase;
    }
    if (carry > 0)
        limbs.push_back(static_cast<std::uint32_t>(carry));
    trim(limbs);
}

BigInt& BigInt::operator+=(const BigInt& rhs)
{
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
    if (lhs.is_negative_ == rhs.is_negative_)
        return BigInt(LimbOps::add_abs(lhs.limbs_, rhs.limbs_),
                      lhs.is_negative_);

    // Opposite signs reduce to subtracting the smaller magnitude from the larger.
    const auto cmp = LimbOps::compare_abs(lhs.limbs_, rhs.limbs_);
    if (cmp == std::strong_ordering::equal)
        return BigInt{};
    if (cmp == std::strong_ordering::greater)
        return BigInt(LimbOps::sub_abs(lhs.limbs_, rhs.limbs_),
                      lhs.is_negative_);
    return BigInt(LimbOps::sub_abs(rhs.limbs_, lhs.limbs_), rhs.is_negative_);
}

BigInt operator-(const BigInt& lhs, const BigInt& rhs)
{
    if (lhs.is_negative_ != rhs.is_negative_)
        return BigInt(LimbOps::add_abs(lhs.limbs_, rhs.limbs_),
                      lhs.is_negative_);

    const auto cmp = LimbOps::compare_abs(lhs.limbs_, rhs.limbs_);
    if (cmp == std::strong_ordering::equal)
        return BigInt{};
    if (cmp == std::strong_ordering::greater)
        return BigInt(LimbOps::sub_abs(lhs.limbs_, rhs.limbs_),
                      lhs.is_negative_);
    return BigInt(LimbOps::sub_abs(rhs.limbs_, lhs.limbs_),
                  !lhs.is_negative_);
}

} // namespace slang::bigint
