/// @file
/// @brief Exact arbitrary-precision rational number (`slang::BigRat`) built on BigInt.

#ifndef SLANG_BIGINT_BIGRAT_HPP
#define SLANG_BIGINT_BIGRAT_HPP

#include "slang/bigint/bigint.hpp"
#include "slang/support/compiler.h"

#include <compare>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace slang::bigint {

/// @brief Exact arbitrary-precision rational fraction `numerator / denominator`.
/// @invariant `denominator > 0`, `gcd(|numerator|, denominator) == 1`, and zero is always `0 / 1`.
class BigRat {
public:
  /// @brief Constructs the exact rational `0/1`.
  BigRat() noexcept;

  /// @brief Constructs an exact integer rational `value/1`.
  /// @param value Integer numerator.
  explicit BigRat(BigInt value);

  /// @brief Constructs an exact integer rational `value/1` from `int64_t`.
  /// @param value Signed 64-bit numerator.
  explicit BigRat(std::int64_t value);

  /// @brief Creates a normalized rational `num / den`, rejecting `den == 0`.
  /// @param num Numerator.
  /// @param den Non-zero denominator.
  /// @return Reduced BigRat, or BigIntError::DivisionByZero.
  [[nodiscard]] static std::expected<BigRat, BigIntError> make(BigInt num, BigInt den);

  /// @brief Parses an exact fraction (`"3/4"`, `"-10/6"`) or exact decimal (`"1.25"`, `"-0.5"`).
  /// @param text Input string.
  /// @return Parsed reduced BigRat, or BigIntError::InvalidFormat / BigIntError::DivisionByZero.
  [[nodiscard]] static std::expected<BigRat, BigIntError> parse(std::string_view text);

  /// @brief Returns the normalized numerator.
  /// @return Const reference to numerator BigInt.
  [[nodiscard]] const BigInt& numerator() const noexcept SLANG_LIFETIMEBOUND {
    return num_;
  }

  /// @brief Returns the strictly positive normalized denominator.
  /// @return Const reference to denominator BigInt.
  [[nodiscard]] const BigInt& denominator() const noexcept SLANG_LIFETIMEBOUND {
    return den_;
  }

  /// @brief Reports whether this rational equals zero.
  /// @return `true` if `numerator == 0`.
  [[nodiscard]] bool is_zero() const noexcept {
    return num_.is_zero();
  }

  /// @brief Reports whether this rational is strictly negative.
  /// @return `true` if `numerator < 0`.
  [[nodiscard]] bool is_negative() const noexcept {
    return num_.is_negative();
  }

  /// @brief Formats the rational as `"p"` when `q == 1`, or `"p/q"` otherwise.
  /// @return Exact rational string.
  [[nodiscard]] std::string to_string() const;

  /// @brief Converts to `double`.
  /// @return The one nearest to the exact value; of two equally near ones the even one.
  [[nodiscard]] double to_double() const noexcept;
  /// @brief Converts to `float`, which is not the same as rounding to_double() once more.
  /// @return The nearest one, as for to_double().
  [[nodiscard]] float to_float() const noexcept;

  /// @brief Returns the exact absolute value `|this|`.
  /// @return Non-negative BigRat.
  [[nodiscard]] BigRat abs() const;

  /// @brief Returns the exact additive inverse `-this`.
  /// @return Negated BigRat.
  [[nodiscard]] BigRat operator-() const;

  /// @brief Returns the exact multiplicative inverse `1 / this`.
  /// @return Reciprocal BigRat, or BigIntError::DivisionByZero if zero.
  [[nodiscard]] std::expected<BigRat, BigIntError> reciprocal() const;

  /// @brief Returns the exact floor integer `floor(this)`.
  /// @return Floor BigInt.
  [[nodiscard]] BigInt floor() const;

  /// @brief Returns the exact ceiling integer `ceil(this)`.
  /// @return Ceiling BigInt.
  [[nodiscard]] BigInt ceil() const;

  /// @brief Returns the integer part truncated toward zero `trunc(this)`.
  /// @return Truncated BigInt.
  [[nodiscard]] BigInt trunc() const;

  /// @brief Adds two exact rationals.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Reduced sum.
  friend BigRat operator+(const BigRat& lhs, const BigRat& rhs);

  /// @brief Subtracts two exact rationals.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Reduced difference.
  friend BigRat operator-(const BigRat& lhs, const BigRat& rhs);

  /// @brief Multiplies two exact rationals.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Reduced product.
  friend BigRat operator*(const BigRat& lhs, const BigRat& rhs);

  /// @brief Divides `*this` by @p rhs exactly.
  /// @param rhs Non-zero divisor.
  /// @return Reduced quotient, or BigIntError::DivisionByZero.
  [[nodiscard]] std::expected<BigRat, BigIntError> checked_div(const BigRat& rhs) const;

  /// @brief Computes what is left of `*this / rhs` when the quotient is cut to a whole number. It
  ///        has the sign of `*this`.
  /// @param rhs Non-zero divisor.
  /// @return The exact remainder, or `DivisionByZero`.
  [[nodiscard]] std::expected<BigRat, BigIntError> checked_mod(const BigRat& rhs) const;

  /// @brief Raises `*this` to any signed integer exponent (negative powers take reciprocal).
  /// @param exponent Signed 64-bit exponent.
  /// @return Exact rational power, or BigIntError::DivisionByZero for `0^negative`.
  [[nodiscard]] std::expected<BigRat, BigIntError> checked_pow(std::int64_t exponent) const;

  /// @brief Exact equality comparison.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return `true` if equal.
  friend bool operator==(const BigRat& lhs, const BigRat& rhs) noexcept;

  /// @brief Exact three-way ordering (`a/b <=> c/d` via `a*d <=> c*b`).
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Strong ordering result.
  friend std::strong_ordering operator<=>(const BigRat& lhs, const BigRat& rhs);

private:
  BigRat(BigInt num, BigInt den);
  void normalize();

  BigInt num_;
  BigInt den_;
};

/// @brief Adds two exact rationals.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Reduced sum.
[[nodiscard]] BigRat operator+(const BigRat& lhs, const BigRat& rhs);

/// @brief Subtracts two exact rationals.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Reduced difference.
[[nodiscard]] BigRat operator-(const BigRat& lhs, const BigRat& rhs);

/// @brief Multiplies two exact rationals.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Reduced product.
[[nodiscard]] BigRat operator*(const BigRat& lhs, const BigRat& rhs);

} // namespace slang::bigint

namespace slang {
using bigint::BigRat;
} // namespace slang

#endif // SLANG_BIGINT_BIGRAT_HPP
