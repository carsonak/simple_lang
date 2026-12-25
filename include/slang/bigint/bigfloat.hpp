/// @file
/// @brief Configurable-precision binary floating-point (`slang::BigFloat`) with `sqrt`, `exp`,
/// `ln`, and `log`.

#ifndef SLANG_BIGINT_BIGFLOAT_HPP
#define SLANG_BIGINT_BIGFLOAT_HPP

#include "slang/bigint/bigint.hpp"
#include "slang/support/compiler.h"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace slang::bigint {

/// @brief Rounding modes supported by BigFloat arithmetic.
enum class RoundingMode : std::uint8_t {
  NearestEven, ///< IEEE-754 round-to-nearest, ties-to-even (default).
  TowardZero,  ///< Truncate toward zero.
  Up,          ///< Round toward +infinity.
  Down,        ///< Round toward -infinity.
};

/// @brief Configurable-precision binary floating-point value `significand * 2^exponent`.
/// @invariant `precision_bits >= 8`; for non-zero values, `|significand|` has bit length
///            `<= precision_bits` (normalized to `precision_bits` after rounding).
class BigFloat {
public:
  /// @brief Default significand precision in bits (~38 decimal digits).
  static constexpr std::size_t kDefaultPrecision = 128;

  /// @brief Constructs `0.0` at @p precision_bits.
  /// @param precision_bits Target significand precision in bits (`>= 8`).
  explicit BigFloat(std::size_t precision_bits = kDefaultPrecision) noexcept;

  /// @brief Constructs a BigFloat from a BigInt at @p precision_bits.
  /// @param value Integer value.
  /// @param precision_bits Target precision in bits.
  /// @param mode Rounding mode applied if `value.bit_length() > precision_bits`.
  explicit BigFloat(BigInt value, std::size_t precision_bits = kDefaultPrecision,
                    RoundingMode mode = RoundingMode::NearestEven);

  /// @brief Constructs a BigFloat from a signed 64-bit integer.
  /// @param value Integer value.
  /// @param precision_bits Target precision in bits.
  explicit BigFloat(std::int64_t value, std::size_t precision_bits = kDefaultPrecision);

  /// @brief Constructs a BigFloat from an IEEE-754 double.
  /// @param value Finite double value.
  /// @param precision_bits Target precision in bits.
  /// @return Normalized BigFloat.
  [[nodiscard]] static BigFloat from_double(double value,
                                            std::size_t precision_bits = kDefaultPrecision);

  /// @brief Constructs a BigFloat directly from `mantissa * 2^exp` and rounds to @p precision_bits.
  /// @param mantissa Signed integer significand.
  /// @param exp Base-2 exponent.
  /// @param precision_bits Target precision in bits.
  /// @param mode Rounding mode.
  /// @return Normalized BigFloat.
  [[nodiscard]] static BigFloat from_mantissa_exp(BigInt mantissa, std::int64_t exp,
                                                  std::size_t precision_bits = kDefaultPrecision,
                                                  RoundingMode mode = RoundingMode::NearestEven);

  /// @brief Parses a decimal or scientific string (`"3.14159"`, `"-1.25e-4"`) at @p precision_bits.
  /// @param text Input string.
  /// @param precision_bits Target significand precision in bits.
  /// @return Parsed BigFloat, or BigIntError::InvalidFormat.
  [[nodiscard]] static std::expected<BigFloat, BigIntError>
  parse(std::string_view text, std::size_t precision_bits = kDefaultPrecision);

  /// @brief Returns the configured significand precision in bits.
  /// @return Precision in bits.
  [[nodiscard]] std::size_t precision() const noexcept {
    return prec_;
  }

  /// @brief Returns the underlying signed significand `m`.
  /// @return Const reference to significand BigInt.
  [[nodiscard]] const BigInt& mantissa() const noexcept SLANG_LIFETIMEBOUND {
    return mantissa_;
  }

  /// @brief Returns the binary exponent `e` (`value == mantissa * 2^e`).
  /// @return Base-2 exponent.
  [[nodiscard]] std::int64_t exponent() const noexcept {
    return exp_;
  }

  /// @brief Returns the power of two just above this number.
  /// @return The smallest `m` with `|*this| < 2^m`, or 0 for zero.
  [[nodiscard]] std::int64_t magnitude() const noexcept;

  /// @brief Reports whether this value equals zero.
  /// @return `true` if zero.
  [[nodiscard]] bool is_zero() const noexcept {
    return mantissa_.is_zero();
  }

  /// @brief Reports whether this value is strictly negative.
  /// @return `true` if `< 0`.
  [[nodiscard]] bool is_negative() const noexcept {
    return mantissa_.is_negative();
  }

  /// @brief Converts to `double`.
  /// @return The one nearest to the exact value; of two equally near ones the even one.
  [[nodiscard]] double to_double() const noexcept;
  /// @brief Converts to `float`, which is not the same as rounding to_double() once more.
  /// @return The nearest one, as for to_double().
  [[nodiscard]] float to_float() const noexcept;

  /// @brief Formats as a decimal string with @p decimal_digits significant digits.
  /// @param decimal_digits Requested significant decimal digits (`0` derives from `precision()`).
  /// @return Decimal string representation.
  [[nodiscard]] std::string to_string(std::size_t decimal_digits = 0) const;

  /// @brief Formats with a fixed number of digits after the point.
  ///
  /// Rounds to the nearest such number, and to the even one when two are as near, like the standard
  /// library does for `double`.
  /// @param decimals Digits after the point; there is no point with 0.
  /// @return Decimal string representation.
  [[nodiscard]] std::string to_fixed(std::size_t decimals) const;

  /// @brief Returns `|this|`.
  /// @return Non-negative BigFloat.
  [[nodiscard]] BigFloat abs() const;

  /// @brief Returns `-this`.
  /// @return Negated BigFloat.
  [[nodiscard]] BigFloat operator-() const;

  /// @brief Returns a copy rounded to @p new_prec bits under @p mode.
  /// @param new_prec Target precision in bits (`>= 8`).
  /// @param mode Rounding mode.
  /// @return Re-rounded BigFloat.
  [[nodiscard]] BigFloat with_precision(std::size_t new_prec,
                                        RoundingMode mode = RoundingMode::NearestEven) const;

  /// @brief Adds two BigFloats using `max(lhs.precision(), rhs.precision())`.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Rounded sum.
  friend BigFloat operator+(const BigFloat& lhs, const BigFloat& rhs);

  /// @brief Subtracts two BigFloats.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Rounded difference.
  friend BigFloat operator-(const BigFloat& lhs, const BigFloat& rhs);

  /// @brief Multiplies two BigFloats.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Rounded product.
  friend BigFloat operator*(const BigFloat& lhs, const BigFloat& rhs);

  /// @brief Divides `*this` by @p rhs at `max(precision(), rhs.precision())`.
  /// @param rhs Non-zero divisor.
  /// @param mode Rounding mode.
  /// @return Rounded quotient, or BigIntError::DivisionByZero.
  [[nodiscard]] std::expected<BigFloat, BigIntError>
  checked_div(const BigFloat& rhs, RoundingMode mode = RoundingMode::NearestEven) const;

  /// @brief Computes what is left of `*this / rhs` when the quotient is cut to a whole number. It
  ///        has the sign of `*this`, and is exact, like `fmod`.
  /// @param rhs Non-zero divisor.
  /// @return The remainder in the higher of both precisions, or `DivisionByZero`.
  [[nodiscard]] std::expected<BigFloat, BigIntError> checked_mod(const BigFloat& rhs) const;

  /// @brief Computes `sqrt(*this)` via quadratically convergent Newton-Raphson iteration.
  /// @return Rounded square root, or BigIntError::DomainError if negative.
  [[nodiscard]] std::expected<BigFloat, BigIntError> checked_sqrt() const;

  /// @brief Computes `e^(*this)` via range reduction and Taylor series.
  /// @return Rounded exponential value, 0 when it is far too small, or BigIntError::Overflow when
  /// it
  ///         is far too large; near the end of the range, magnitude() tells.
  [[nodiscard]] std::expected<BigFloat, BigIntError> checked_exp() const;

  /// @brief Computes natural logarithm `ln(*this)` via binary reduction and `atanh` series.
  /// @return Rounded natural logarithm, or BigIntError::DomainError if `<= 0`.
  [[nodiscard]] std::expected<BigFloat, BigIntError> checked_ln() const;

  /// @brief Computes base-2 logarithm `log2(*this) = ln(*this) / ln(2)`.
  /// @return Rounded base-2 logarithm, or BigIntError::DomainError if `<= 0`.
  [[nodiscard]] std::expected<BigFloat, BigIntError> checked_log2() const;

  /// @brief Computes base-10 logarithm `log10(*this) = ln(*this) / ln(10)`.
  /// @return Rounded base-10 logarithm, or BigIntError::DomainError if `<= 0`.
  [[nodiscard]] std::expected<BigFloat, BigIntError> checked_log10() const;

  /// @brief Computes arbitrary-base logarithm `log_base(*this) = ln(*this) / ln(base)`.
  /// @param base Positive base `!= 1`.
  /// @return Rounded logarithm, or BigIntError::DomainError if `*this <= 0`, `base <= 0`, or `base
  /// == 1`.
  [[nodiscard]] std::expected<BigFloat, BigIntError> checked_log(const BigFloat& base) const;

  /// @brief Computes high-precision `ln(2)` at @p precision_bits.
  /// @param precision_bits Target significand precision in bits.
  /// @return Rounded `ln(2)`.
  [[nodiscard]] static BigFloat ln2(std::size_t precision_bits = kDefaultPrecision);

  /// @brief Exact mathematical equality comparison across arbitrary exponents.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return `true` if numerically equal.
  friend bool operator==(const BigFloat& lhs, const BigFloat& rhs);

  /// @brief Exact mathematical three-way ordering.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Strong ordering result.
  friend std::strong_ordering operator<=>(const BigFloat& lhs, const BigFloat& rhs);

private:
  void normalize(RoundingMode mode);

  /// @brief Multiplies by a power of ten and rounds to a whole number, without the sign.
  /// @param power The exponent of the ten; below zero it divides.
  /// @return `round(|*this| * 10^power)`.
  [[nodiscard]] BigInt scaled_by_ten(std::int64_t power) const;

  BigInt mantissa_;
  std::int64_t exp_ = 0;
  std::size_t prec_ = kDefaultPrecision;
};

/// @brief Adds two BigFloats.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Rounded sum.
[[nodiscard]] BigFloat operator+(const BigFloat& lhs, const BigFloat& rhs);

/// @brief Subtracts two BigFloats.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Rounded difference.
[[nodiscard]] BigFloat operator-(const BigFloat& lhs, const BigFloat& rhs);

/// @brief Multiplies two BigFloats.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Rounded product.
[[nodiscard]] BigFloat operator*(const BigFloat& lhs, const BigFloat& rhs);

} // namespace slang::bigint

namespace slang {
using bigint::BigFloat;
using bigint::RoundingMode;
} // namespace slang

#endif // SLANG_BIGINT_BIGFLOAT_HPP
