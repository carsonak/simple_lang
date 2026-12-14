/// @file
/// @brief Bitwise (`&`, `|`, `^`, `~`) and bit-shift (`<<`, `>>`) operations on BigInt.

#include "bigint_internal.hpp"

#include <algorithm>

namespace slang::bigint {

std::vector<std::uint64_t>
LimbOps::shl_bits(std::span<const std::uint64_t> a, std::size_t bits)
{
    if (bits == 0 || (a.size() == 1 && a[0] == 0ULL))
        return std::vector<std::uint64_t>(a.begin(), a.end());

    const std::size_t word_shift = bits / 64U;
    const unsigned bit_shift = static_cast<unsigned>(bits % 64U);
    std::vector<std::uint64_t> out(a.size() + word_shift + 1, 0ULL);

    if (bit_shift == 0U) {
        std::copy(a.begin(), a.end(),
                  out.begin() + static_cast<std::ptrdiff_t>(word_shift));
    } else {
        std::uint64_t carry = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            out[i + word_shift] = (a[i] << bit_shift) | carry;
            carry = a[i] >> (64U - bit_shift);
        }
        out[a.size() + word_shift] = carry;
    }
    trim(out);
    return out;
}

std::vector<std::uint64_t>
LimbOps::shr_bits(std::span<const std::uint64_t> a, std::size_t bits)
{
    if (bits == 0)
        return std::vector<std::uint64_t>(a.begin(), a.end());

    const std::size_t word_shift = bits / 64U;
    if (word_shift >= a.size())
        return {0ULL};

    const unsigned bit_shift = static_cast<unsigned>(bits % 64U);
    const std::size_t new_len = a.size() - word_shift;
    std::vector<std::uint64_t> out(new_len, 0ULL);

    if (bit_shift == 0U) {
        for (std::size_t i = 0; i < new_len; ++i)
            out[i] = a[i + word_shift];
    } else {
        for (std::size_t i = 0; i < new_len; ++i) {
            out[i] = a[i + word_shift] >> bit_shift;
            if (i + word_shift + 1 < a.size())
                out[i] |= a[i + word_shift + 1] << (64U - bit_shift);
        }
    }
    trim(out);
    return out;
}

BigInt BigInt::operator~() const { return -(*this + BigInt(1)); }

BigInt BigInt::operator<<(std::size_t bits) const
{
    if (is_zero() || bits == 0)
        return *this;
    return BigInt(LimbOps::shl_bits(limbs_span(), bits), is_negative_);
}

BigInt BigInt::operator>>(std::size_t bits) const
{
    if (is_zero() || bits == 0)
        return *this;
    if (!is_negative_)
        return BigInt(LimbOps::shr_bits(limbs_span(), bits), false);

    // Two's-complement arithmetic right shift on negative integers floors toward -infinity:
    // `-x >> k == -((x - 1) >> k) - 1`.
    const BigInt mag_minus_one = this->abs() - BigInt(1);
    const BigInt shifted(LimbOps::shr_bits(mag_minus_one.limbs_span(), bits),
                         false);
    return -(shifted + BigInt(1));
}

namespace {

/// @brief Applies a 64-bit wordwise two's-complement bitwise operation to two signed BigInts.
/// @tparam WordOp Callable `(uint64_t, uint64_t) -> uint64_t`.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @param op Wordwise bitwise operator.
/// @return Resulting signed BigInt.
template <typename WordOp>
BigInt apply_twos_complement_op(const BigInt& lhs, const BigInt& rhs, WordOp op)
{
    const std::size_t max_bits = std::max(lhs.bit_length(), rhs.bit_length()) + 2;
    const std::size_t words = (max_bits + 63U) / 64U;
    const std::size_t width = words * 64U;

    const auto lw = lhs.to_twos_complement_words(width);
    const auto rw = rhs.to_twos_complement_words(width);
    std::vector<std::uint64_t> out(words, 0ULL);
    for (std::size_t i = 0; i < words; ++i)
        out[i] = op(lw[i], rw[i]);
    return BigInt::from_twos_complement_words(out, true);
}

} // namespace

BigInt operator&(const BigInt& lhs, const BigInt& rhs)
{
    return apply_twos_complement_op(
        lhs, rhs, [](std::uint64_t a, std::uint64_t b) { return a & b; });
}

BigInt operator|(const BigInt& lhs, const BigInt& rhs)
{
    return apply_twos_complement_op(
        lhs, rhs, [](std::uint64_t a, std::uint64_t b) { return a | b; });
}

BigInt operator^(const BigInt& lhs, const BigInt& rhs)
{
    return apply_twos_complement_op(
        lhs, rhs, [](std::uint64_t a, std::uint64_t b) { return a ^ b; });
}

} // namespace slang::bigint
