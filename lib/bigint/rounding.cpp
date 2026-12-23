/// @file
/// @brief Rounding numbers of any size to `f32` and `f64`, exactly once.
///
/// All conversions end in nearest(). Whoever rounds in steps, such as limb by limb or first to
/// `f64` and then to `f32`, is off by one step now and then.

#include "slang/bigint/bigfloat.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/bigint/bigrat.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>

namespace slang::bigint {

namespace {

constexpr int kHeadBits = 64;

/// @brief The front of a number: `(bits + rest) * 2^exponent`, with the highest bit of `bits` set.
struct Head {
  std::uint64_t bits;
  std::int64_t exponent;
  bool has_rest; ///< whether the rest, which is below 1, is above 0
};

/// @brief Takes the highest 64 bits of a number.
/// @param limbs Its limbs, lowest first; the last one is not 0.
/// @param exponent Power of two that it is multiplied by.
/// @param has_rest Whether the number goes on below its lowest limb.
/// @return The front, with everything below it in `has_rest`.
Head head_of(std::span<const std::uint64_t> limbs, std::int64_t exponent, bool has_rest) noexcept {
  const int zeros = std::countl_zero(limbs.back());
  const auto below = limbs.first(limbs.size() - 1);
  Head head{.bits = limbs.back() << zeros,
            .exponent = exponent + static_cast<std::int64_t>(below.size()) * kHeadBits - zeros,
            .has_rest = has_rest};
  if (below.empty())
    return head;
  if (zeros > 0)
    head.bits |= below.back() >> (kHeadBits - zeros);
  head.has_rest |= (below.back() << zeros) != 0 ||
                   std::ranges::any_of(below.first(below.size() - 1),
                                       [](std::uint64_t limb) { return limb != 0; });
  return head;
}

/// @brief Rounds to the nearest number that @p Float has; of two equally near ones, to the even
/// one.
/// @tparam Float `float` or `double`.
/// @param head The number.
/// @return The nearest one: 0, a subnormal number, or infinity where @p Float ends.
template <std::floating_point Float> Float round_head(const Head& head) noexcept {
  using Limits = std::numeric_limits<Float>;
  constexpr std::int64_t kSmallestUnit = Limits::min_exponent - Limits::digits;
  if (head.exponent >= Limits::max_exponent)
    return Limits::infinity();

  // What the last digit of the result is worth. Subnormal numbers have fewer digits.
  const std::int64_t unit =
      std::max<std::int64_t>(head.exponent + kHeadBits - Limits::digits, kSmallestUnit);
  const std::int64_t dropped = unit - head.exponent;
  if (dropped > kHeadBits)
    return Float{0}; // less than half of the smallest number
  std::uint64_t kept = dropped == kHeadBits ? 0 : head.bits >> dropped;
  const std::uint64_t half = std::uint64_t{1} << (dropped - 1);
  const bool is_above_half = (head.bits & (half - 1)) != 0 || head.has_rest;
  if ((head.bits & half) != 0 && (is_above_half || kept % 2 != 0))
    ++kept;
  return std::ldexp(static_cast<Float>(kept), static_cast<int>(unit));
}

/// @brief Rounds a quotient.
/// @tparam Float `float` or `double`.
/// @param num Numerator, not 0.
/// @param den Denominator, above 0.
/// @return The number of @p Float that is nearest to the exact quotient.
template <std::floating_point Float> Float round_quotient(const BigInt& num, const BigInt& den) {
  // With this shift the quotient has more bits than the head, and the remainder tells the rest.
  const std::int64_t shift = kHeadBits + 1 + static_cast<std::int64_t>(den.bit_length()) -
                             static_cast<std::int64_t>(num.bit_length());
  const auto size = static_cast<std::size_t>(std::abs(shift));
  const DivModResult divided =
      (shift >= 0 ? (num << size).checked_divmod(den) : num.checked_divmod(den << size)).value();
  return divided.quotient.nearest<Float>(-shift, !divided.remainder.is_zero());
}

} // namespace

template <std::floating_point Float>
Float BigInt::nearest(std::int64_t exponent, bool has_rest) const noexcept {
  if (is_zero())
    return Float{0};
  // Far beyond both ends of every type, and far from overflowing below
  constexpr std::int64_t kFarAway = std::int64_t{1} << 48;
  const auto size =
      round_head<Float>(head_of(limbs_span(), std::clamp(exponent, -kFarAway, kFarAway), has_rest));
  return is_negative_ ? -size : size;
}

template float BigInt::nearest(std::int64_t exponent, bool has_rest) const noexcept;
template double BigInt::nearest(std::int64_t exponent, bool has_rest) const noexcept;

double BigInt::to_double() const noexcept {
  return nearest<double>();
}

float BigInt::to_float() const noexcept {
  return nearest<float>();
}

double BigRat::to_double() const noexcept {
  return num_.is_zero() ? 0.0 : round_quotient<double>(num_, den_);
}

float BigRat::to_float() const noexcept {
  return num_.is_zero() ? 0.0F : round_quotient<float>(num_, den_);
}

double BigFloat::to_double() const noexcept {
  return mantissa_.nearest<double>(exp_);
}

float BigFloat::to_float() const noexcept {
  return mantissa_.nearest<float>(exp_);
}

} // namespace slang::bigint
