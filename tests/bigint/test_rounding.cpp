/// @file
/// @brief Every number type turns into the nearest `f32` and `f64`.
///
/// The property is checked with exact fractions, not by computing the result a second time: no
/// neighbour of the result is nearer, and of two equally near ones the even one was taken.

#include "../support/test_key.hpp"

#include "slang/bigint/bigfloat.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/bigint/bigrat.hpp"

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <type_traits>

using slang::BigInt;
using slang::BigRat;
using slang::bigint::BigFloat;
namespace test_support = slang::test_support;

namespace {

/// @brief `value * 2^exponent`, exactly.
BigRat scaled(const BigInt& value, std::int64_t exponent) {
  const BigInt power = BigInt(1) << static_cast<std::size_t>(std::abs(exponent));
  return exponent >= 0 ? BigRat(value * power) : BigRat::make(value, power).value();
}

/// @brief The digits of a finite float as a whole number.
struct Digits {
  std::int64_t digits;
  int exponent;
};

template <class Float> Digits digits_of(Float value) {
  constexpr int kDigits = std::numeric_limits<Float>::digits;
  int exponent = 0;
  const Float fraction = std::frexp(value, &exponent);
  return {.digits = static_cast<std::int64_t>(std::ldexp(fraction, kDigits)),
          .exponent = exponent - kDigits};
}

/// @brief A float as an exact fraction. Infinity counts as the first power of two that does not
///        fit, since that is how far away rounding takes it to be.
template <class Float> BigRat exactly(Float value) {
  if (std::isinf(value))
    return scaled(BigInt(value > 0 ? 1 : -1), std::numeric_limits<Float>::max_exponent);
  const auto [digits, exponent] = digits_of(value);
  return scaled(BigInt(digits), exponent);
}

/// @brief Whether the last digit is even, counted in units that are never smaller than the smallest
///        number of the type.
template <class Float> bool is_even(Float value) {
  using Limits = std::numeric_limits<Float>;
  if (std::isinf(value))
    return true;
  const auto [digits, exponent] = digits_of(value);
  const int lost = Limits::min_exponent - Limits::digits - exponent;
  return ((lost > 0 ? digits >> lost : digits) & 1) == 0;
}

/// @brief Fails unless @p rounded is the nearest float to @p exact.
template <class Float> void check_nearest(const BigRat& exact, Float rounded) {
  constexpr Float kInfinity = std::numeric_limits<Float>::infinity();
  INFO(exact.to_string() << " became " << rounded);
  REQUIRE_FALSE(std::isnan(rounded));
  const BigRat off = (exact - exactly(rounded)).abs();
  for (const Float direction : {-kInfinity, kInfinity}) {
    if (rounded == direction)
      continue;
    const BigRat other = (exact - exactly(std::nextafter(rounded, direction))).abs();
    REQUIRE((off < other || (off == other && is_even(rounded))));
  }
}

/// @brief A random number of exactly @p bits bits.
BigInt random_bits(std::mt19937_64& random, std::size_t bits) {
  BigInt value(1);
  for (std::size_t made = 1; made < bits; ++made)
    value = (value << 1) + BigInt(static_cast<std::int64_t>(random() & 1U));
  return value;
}

template <class Float, class Number> Float convert(const Number& number) {
  if constexpr (std::is_same_v<Float, float>)
    return number.to_float();
  else
    return number.to_double();
}

} // namespace

TEMPLATE_TEST_CASE("Whole numbers and fractions become the nearest float", "[bigint][rounding]",
                   float, double) {
  std::mt19937_64 random(20261223U + test_support::test_key());
  INFO("SLANG_TEST_KEY=" << test_support::test_key());
  for (std::size_t bits = 1; bits < 220; ++bits) {
    const BigInt whole = random_bits(random, bits);
    check_nearest(BigRat(whole), convert<TestType>(whole));
    check_nearest(BigRat(-whole), convert<TestType>(-whole));
    check_nearest(BigRat(whole), convert<TestType>(BigFloat(whole, 512)));
    for (const std::size_t below : {1UL, 40UL, 64UL, 130UL, 219UL}) {
      const BigRat ratio = BigRat::make(whole, random_bits(random, below)).value();
      check_nearest(ratio, convert<TestType>(ratio));
      check_nearest(-ratio, convert<TestType>(-ratio));
    }
  }
}

TEMPLATE_TEST_CASE("Numbers halfway between two floats become the even one", "[bigint][rounding]",
                   float, double) {
  std::mt19937_64 random(7U + test_support::test_key());
  INFO("SLANG_TEST_KEY=" << test_support::test_key());
  constexpr std::size_t kDigits = std::numeric_limits<TestType>::digits;
  for (std::size_t shift = 1; shift < 140; ++shift) {
    const BigInt halfway = (random_bits(random, kDigits) << shift) + (BigInt(1) << (shift - 1));
    for (const std::int64_t beside : {-1, 0, 1}) {
      const BigInt whole = halfway + BigInt(beside);
      check_nearest(BigRat(whole), convert<TestType>(whole));
    }
    // A rest that is far smaller than the digits still decides.
    const BigRat tiny = scaled(BigInt(1), -400);
    check_nearest(BigRat(halfway) + tiny, convert<TestType>(BigRat(halfway) + tiny));
    check_nearest(BigRat(halfway) - tiny, convert<TestType>(BigRat(halfway) - tiny));
  }
}

TEMPLATE_TEST_CASE("Both ends of the range are exact as well", "[bigint][rounding]", float,
                   double) {
  using Limits = std::numeric_limits<TestType>;
  std::mt19937_64 random(11U + test_support::test_key());
  INFO("SLANG_TEST_KEY=" << test_support::test_key());
  constexpr int kSmallest = Limits::min_exponent - Limits::digits;
  for (int exponent = kSmallest - 6; exponent < kSmallest + Limits::digits + 4; ++exponent) {
    const BigInt digits = random_bits(random, 70);
    const BigRat small = scaled(digits, exponent - 69);
    check_nearest(small, convert<TestType>(small));
    check_nearest(small, convert<TestType>(BigFloat::from_mantissa_exp(digits, exponent - 69)));
  }
  const BigInt most = BigInt(1) << static_cast<std::size_t>(Limits::max_exponent);
  const BigInt step = BigInt(1) << static_cast<std::size_t>(Limits::max_exponent - Limits::digits);
  CHECK(convert<TestType>(most) == Limits::infinity());
  CHECK(convert<TestType>(-most) == -Limits::infinity());
  CHECK(convert<TestType>(most - step) == Limits::max());
  CHECK(convert<TestType>(most - (step >> 1)) == Limits::infinity());
  CHECK(convert<TestType>(most - (step >> 1) - BigInt(1)) == Limits::max());
  CHECK(convert<TestType>(scaled(BigInt(1), kSmallest)) == Limits::denorm_min());
  CHECK(convert<TestType>(scaled(BigInt(1), kSmallest - 1)) == TestType{0});
  CHECK(convert<TestType>(BigInt(0)) == TestType{0});
  CHECK(convert<TestType>(BigFloat::from_mantissa_exp(BigInt(1), std::int64_t{1} << 60)) ==
        Limits::infinity());
  CHECK(convert<TestType>(BigFloat::from_mantissa_exp(BigInt(1), -(std::int64_t{1} << 60))) ==
        TestType{0});
}

TEST_CASE("A fraction of two numbers beyond every float is not NaN", "[bigint][rounding]") {
  const BigInt large = BigInt(10).checked_pow(400).value();
  CHECK(BigRat::make(large * BigInt(3) + BigInt(1), large * BigInt(4)).value().to_double() == 0.75);
  CHECK(BigRat::make(BigInt(1), large).value().to_double() == 0.0);
}
