/// @file
/// @brief Arbitrary-precision signed integer (`slang::BigInt`) public API (base-2^64 + SVO).

#ifndef SLANG_BIGINT_BIGINT_HPP
#define SLANG_BIGINT_BIGINT_HPP

#include "slang/support/compiler.h"

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slang {
/// @brief Arbitrary-precision numeric library (`BigInt`, `BigRat`, `BigFloat`).
namespace bigint {

/// @brief Error codes returned by fallible arbitrary-precision operations (`-fno-exceptions`).
enum class BigIntError : std::uint8_t {
  InvalidFormat,    ///< Malformed numeric literal, prefix, or separator placement.
  InvalidRadix,     ///< Requested radix is outside the supported `[2, 62]` range.
  DivisionByZero,   ///< Attempted division, modulo, or inverse by zero.
  NegativeExponent, ///< Attempted integer exponentiation with a negative exponent.
  Overflow,         ///< Value does not fit in the requested fixed-width target type.
  DomainError,      ///< Invalid mathematical domain (e.g. `isqrt` of negative, `ilog` of `<= 0`,
                    ///< non-invertible modulus).
};

struct DivModResult;

/// @brief Arbitrary-precision signed integer backed by base-2^64 limbs with Small-Value
///        Optimization (zero heap allocation for magnitudes `< 2^64`).
/// @invariant Zero is always inline with `inline_limb_ == 0` and `is_negative_ == false`.
///            Heap limbs (`!is_inline_`) always have `heap_limbs_.size() >= 2` and
///            `heap_limbs_.back() != 0`.
class BigInt {
public:
  /// @brief Constructs a BigInt representing `0` (zero heap allocation).
  BigInt() noexcept;

  /// @brief Constructs a BigInt from a signed 64-bit integer (zero heap allocation).
  /// @param value Initial signed integer value.
  explicit BigInt(std::int64_t value) noexcept;

  /// @brief Constructs a non-negative BigInt from an unsigned 64-bit integer (zero heap
  /// allocation).
  /// @param value Initial unsigned integer value.
  /// @return BigInt holding @p value.
  [[nodiscard]] static BigInt from_u64(std::uint64_t value) noexcept;

  /// @brief Constructs a BigInt from little-endian 64-bit two's-complement words (LLVM `APInt`
  /// interop).
  /// @param words Little-endian 64-bit words.
  /// @param is_signed When `true`, interprets the highest bit of the last word as sign bit.
  /// @return Decoded BigInt.
  [[nodiscard]] static BigInt from_twos_complement_words(std::span<const std::uint64_t> words,
                                                         bool is_signed);

  /// @brief Parses a decimal or prefixed integer literal (`0b`, `0o`, `0x`, `0z`).
  /// @param text Input string with optional leading `+`/`-` and `_` digit separators.
  /// @return Parsed BigInt on success, or BigIntError::InvalidFormat.
  /// @note `0x`/`0X` accepts `[0-9A-Fa-f]`; `0z`/`0Z` parses base 62 (`[0-9A-Za-z]`).
  [[nodiscard]] static std::expected<BigInt, BigIntError> parse(std::string_view text);

  /// @brief Parses an integer in an explicit radix in `[2, 62]`.
  /// @param text Input digits with optional leading `+`/`-` and `_` separators.
  /// @param radix Base in `[2, 62]` (`[0-9A-Z]` for `11..36`, `[0-9A-Za-z]` for `37..62`).
  /// @return Parsed BigInt, BigIntError::InvalidRadix, or BigIntError::InvalidFormat.
  [[nodiscard]] static std::expected<BigInt, BigIntError> parse_radix(std::string_view text,
                                                                      int radix);

  /// @brief Formats the integer as a base-10 string.
  /// @return Decimal representation with leading `'-'` if negative.
  [[nodiscard]] std::string to_string() const;

  /// @brief Formats the integer in any radix in `[2, 62]`.
  /// @param radix Target base using `[0-9A-Za-z]`.
  /// @return Formatted string on success, or BigIntError::InvalidRadix.
  [[nodiscard]] std::expected<std::string, BigIntError> to_string(int radix) const;

  /// @brief Converts to signed 64-bit integer with exact range checking.
  /// @return `std::int64_t` value, or BigIntError::Overflow if outside `[-2^63, 2^63-1]`.
  [[nodiscard]] std::expected<std::int64_t, BigIntError> to_i64() const noexcept;

  /// @brief Converts to unsigned 64-bit integer with exact range checking.
  /// @return `std::uint64_t` value, or BigIntError::Overflow if negative or `>= 2^64`.
  [[nodiscard]] std::expected<std::uint64_t, BigIntError> to_u64() const noexcept;

  /// @brief Converts to `double`.
  /// @return The nearest one; of two equally near ones the even one. Infinite when out of range.
  [[nodiscard]] double to_double() const noexcept;
  /// @brief Converts to `float`, which is not the same as rounding to_double() once more.
  /// @return The nearest one, as for to_double().
  [[nodiscard]] float to_float() const noexcept;

  /// @brief Rounds a number that this one is the beginning of: its size is
  ///        `(|this| + rest) * 2^exponent`, and it has the same sign.
  /// @tparam Float `float` or `double`.
  /// @param exponent Power of two.
  /// @param has_rest Whether there is a rest between 0 and 1. This number then needs two bits more
  ///        than @p Float has digits, or the rest would decide where it cannot.
  /// @return The nearest @p Float, as for to_double().
  template <std::floating_point Float>
  [[nodiscard]] Float nearest(std::int64_t exponent = 0, bool has_rest = false) const noexcept;

  /// @brief Exports the value as little-endian 64-bit two's-complement words for LLVM `APInt`.
  /// @param bit_width Target bit width (`>= 1`).
  /// @return Little-endian 64-bit words of length `ceil(bit_width / 64)`.
  [[nodiscard]] std::vector<std::uint64_t> to_twos_complement_words(std::size_t bit_width) const;

  /// @brief Checks whether this value equals zero.
  /// @return `true` if the value is zero.
  [[nodiscard]] bool is_zero() const noexcept;

  /// @brief Checks whether this value is strictly negative.
  /// @return `true` if less than zero (`false` for zero).
  [[nodiscard]] bool is_negative() const noexcept {
    return is_negative_;
  }

  /// @brief Checks whether this value is even.
  /// @return `true` if divisible by 2.
  [[nodiscard]] bool is_even() const noexcept;

  /// @brief Checks whether this value is odd.
  /// @return `true` if not divisible by 2.
  [[nodiscard]] bool is_odd() const noexcept {
    return !is_even();
  }

  /// @brief Returns the number of bits required to represent `|this|` (`0` for zero).
  /// @return Bit length of the magnitude.
  [[nodiscard]] std::size_t bit_length() const noexcept;

  /// @brief Returns the number of base-2^64 limbs currently stored (`1` for inline values).
  /// @return Limb count (always at least `1`).
  [[nodiscard]] std::size_t limb_count() const noexcept {
    return is_inline_ ? 1U : heap_limbs_.size();
  }

  /// @brief Reports whether this BigInt uses inline Small-Value Optimization (zero heap
  /// allocation).
  /// @return `true` if stored inline without heap memory.
  [[nodiscard]] bool is_inline() const noexcept {
    return is_inline_;
  }

  /// @brief Returns the absolute value `|this|`.
  /// @return Non-negative BigInt with the same magnitude.
  [[nodiscard]] BigInt abs() const;

  /// @brief Unary plus identity operator.
  /// @return Copy of `*this`.
  [[nodiscard]] BigInt operator+() const;

  /// @brief Unary negation operator.
  /// @return Negated BigInt (`-0` normalizes to `0`).
  [[nodiscard]] BigInt operator-() const;

  /// @brief Two's-complement bitwise NOT (`~x == -(x + 1)`).
  /// @return Bitwise-inverted BigInt.
  [[nodiscard]] BigInt operator~() const;

  /// @brief Multiplies by `(2^64)^count` by prepending zero 64-bit limbs.
  /// @param count Number of 64-bit limbs to shift left.
  /// @return Left-shifted BigInt preserving sign for non-zero values.
  [[nodiscard]] BigInt shift_left_limbs(std::size_t count) const;

  /// @brief Divides by `(2^64)^count` (truncated toward zero) by dropping low 64-bit limbs.
  /// @param count Number of 64-bit limbs to shift right.
  /// @return Right-shifted BigInt (`0` if `count >= limb_count()`).
  [[nodiscard]] BigInt shift_right_limbs(std::size_t count) const;

  /// @brief Left-shifts by @p bits bit positions (`*this * 2^bits`).
  /// @param bits Bit count.
  /// @return Bit-shifted BigInt.
  [[nodiscard]] BigInt operator<<(std::size_t bits) const;

  /// @brief Arithmetic right-shift by @p bits bit positions (floor division by `2^bits`, matching
  /// Python/two's-complement).
  /// @param bits Bit count.
  /// @return Arithmetic right-shifted BigInt.
  [[nodiscard]] BigInt operator>>(std::size_t bits) const;

  /// @brief Two's-complement bitwise AND.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return `lhs & rhs`.
  friend BigInt operator&(const BigInt& lhs, const BigInt& rhs);

  /// @brief Two's-complement bitwise OR.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return `lhs | rhs`.
  friend BigInt operator|(const BigInt& lhs, const BigInt& rhs);

  /// @brief Two's-complement bitwise XOR.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return `lhs ^ rhs`.
  friend BigInt operator^(const BigInt& lhs, const BigInt& rhs);

  /// @brief Adds @p rhs to this BigInt in place.
  /// @param rhs Addend.
  /// @return Reference to `*this`.
  BigInt& operator+=(const BigInt& rhs);

  /// @brief Subtracts @p rhs from this BigInt in place.
  /// @param rhs Subtrahend.
  /// @return Reference to `*this`.
  BigInt& operator-=(const BigInt& rhs);

  /// @brief Multiplies this BigInt by @p rhs in place.
  /// @param rhs Multiplier.
  /// @return Reference to `*this`.
  BigInt& operator*=(const BigInt& rhs);

  /// @brief Adds two BigInt values.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Sum `lhs + rhs`.
  friend BigInt operator+(const BigInt& lhs, const BigInt& rhs);

  /// @brief Subtracts @p rhs from @p lhs.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Difference `lhs - rhs`.
  friend BigInt operator-(const BigInt& lhs, const BigInt& rhs);

  /// @brief Multiplies two BigInt values using schoolbook or Karatsuba multiplication.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Product `lhs * rhs`.
  friend BigInt operator*(const BigInt& lhs, const BigInt& rhs);

  /// @brief Performs truncated-toward-zero division and remainder (`a == q*b + r`) using Knuth
  ///        Algorithm D and Burnikel-Ziegler recursive division.
  /// @param divisor Non-zero divisor.
  /// @return Quotient and remainder, or BigIntError::DivisionByZero.
  [[nodiscard]] std::expected<DivModResult, BigIntError>
  checked_divmod(const BigInt& divisor) const;

  /// @brief Performs floored division and remainder (`a == q*b + r`).
  /// @param divisor Non-zero divisor.
  /// @return Quotient and remainder (remainder keeps divisor's sign), or
  /// BigIntError::DivisionByZero.
  [[nodiscard]] std::expected<DivModResult, BigIntError>
  checked_divmod_floor(const BigInt& divisor) const;

  /// @brief Performs truncated-toward-zero division.
  /// @param divisor Non-zero divisor.
  /// @return Truncated quotient, or BigIntError::DivisionByZero.
  [[nodiscard]] std::expected<BigInt, BigIntError> checked_div(const BigInt& divisor) const;

  /// @brief Computes the truncated-division remainder.
  /// @param divisor Non-zero divisor.
  /// @return Remainder matching dividend sign, or BigIntError::DivisionByZero.
  [[nodiscard]] std::expected<BigInt, BigIntError> checked_mod(const BigInt& divisor) const;

  /// @brief Raises `*this` to a non-negative integer power (`0^0 == 1`, `0^n == 0`).
  /// @param exponent Non-negative exponent.
  /// @return Result of exponentiation by squaring, or BigIntError::NegativeExponent.
  [[nodiscard]] std::expected<BigInt, BigIntError> checked_pow(std::int64_t exponent) const;

  /// @brief Raises this value to a power of any size.
  /// @param exponent Exponent.
  /// @param max_bits Largest result to compute, so that a mistake cannot use
  ///                 up the memory. 0, 1, and -1 take any exponent.
  /// @return The power, BigIntError::NegativeExponent, or BigIntError::Overflow.
  [[nodiscard]] std::expected<BigInt, BigIntError> checked_pow(const BigInt& exponent,
                                                               std::int64_t max_bits) const;

  /// @brief Computes exact floor integer square root `floor(sqrt(*this))` via Newton's method.
  /// @return Floor square root, or BigIntError::DomainError if negative.
  [[nodiscard]] std::expected<BigInt, BigIntError> checked_isqrt() const;

  /// @brief Computes exact floor base-2 logarithm `floor(log2(*this))` in O(1).
  /// @return Floor log2, or BigIntError::DomainError if `<= 0`.
  [[nodiscard]] std::expected<std::size_t, BigIntError> checked_ilog2() const noexcept;

  /// @brief Computes exact floor base-10 logarithm `floor(log10(*this))`.
  /// @return Floor log10, or BigIntError::DomainError if `<= 0`.
  [[nodiscard]] std::expected<std::size_t, BigIntError> checked_ilog10() const;

  /// @brief Computes exact floor logarithm `floor(log_base(*this))` for any `base >= 2`.
  /// @param base Logarithm base (`>= 2`).
  /// @return Floor logarithm, or BigIntError::DomainError if `*this <= 0` or `base < 2`.
  [[nodiscard]] std::expected<std::size_t, BigIntError> checked_ilog(const BigInt& base) const;

  /// @brief Computes modular exponentiation `(this^exponent) mod modulus` in `[0, |modulus|)`.
  /// @param exponent Non-negative exponent.
  /// @param modulus Non-zero modulus.
  /// @return Modular power, or BigIntError::NegativeExponent / BigIntError::DivisionByZero.
  [[nodiscard]] std::expected<BigInt, BigIntError> checked_pow_mod(const BigInt& exponent,
                                                                   const BigInt& modulus) const;

  /// @brief Computes the modular multiplicative inverse `x` in `[0, m)` such that `(this * x) % m
  /// == 1`.
  /// @param modulus Positive modulus (`>= 2`).
  /// @return Modular inverse, or BigIntError::DomainError if `gcd(this, m) != 1` or `m <= 1`.
  [[nodiscard]] std::expected<BigInt, BigIntError> checked_mod_inv(const BigInt& modulus) const;

  /// @brief Computes the non-negative greatest common divisor `gcd(|a|, |b|)`.
  /// @param a First integer.
  /// @param b Second integer.
  /// @return Non-negative GCD (`gcd(0, 0) == 0`).
  [[nodiscard]] static BigInt gcd(const BigInt& a, const BigInt& b);

  /// @brief Computes the non-negative least common multiple `lcm(|a|, |b|)`.
  /// @param a First integer.
  /// @param b Second integer.
  /// @return Non-negative LCM (`0` if either operand is zero).
  [[nodiscard]] static BigInt lcm(const BigInt& a, const BigInt& b);

  /// @brief Compares two BigInt values for equality.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return `true` if both values are equal.
  friend bool operator==(const BigInt& lhs, const BigInt& rhs) noexcept;

  /// @brief Three-way orders two BigInt values.
  /// @param lhs Left operand.
  /// @param rhs Right operand.
  /// @return Strong ordering result.
  friend std::strong_ordering operator<=>(const BigInt& lhs, const BigInt& rhs) noexcept;

  /// @brief Compares a BigInt with a signed 64-bit integer for equality.
  /// @param lhs Left BigInt operand.
  /// @param rhs Right integer operand.
  /// @return `true` if equal.
  friend bool operator==(const BigInt& lhs, std::int64_t rhs) noexcept;

  /// @brief Three-way orders a BigInt against a signed 64-bit integer.
  /// @param lhs Left BigInt operand.
  /// @param rhs Right integer operand.
  /// @return Strong ordering result.
  friend std::strong_ordering operator<=>(const BigInt& lhs, std::int64_t rhs) noexcept;

private:
  friend struct LimbOps;

  BigInt(std::vector<std::uint64_t> limbs, bool negative) noexcept;
  void set_limbs(std::vector<std::uint64_t> limbs, bool negative) noexcept;

  [[nodiscard]] std::span<const std::uint64_t> limbs_span() const noexcept SLANG_LIFETIMEBOUND {
    return is_inline_ ? std::span<const std::uint64_t>(&inline_limb_, 1)
                      : std::span<const std::uint64_t>(heap_limbs_);
  }

  std::uint64_t inline_limb_ = 0;
  std::vector<std::uint64_t> heap_limbs_;
  bool is_inline_ = true;
  bool is_negative_ = false;
};

/// @brief Adds two BigInt values.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Sum `lhs + rhs`.
[[nodiscard]] BigInt operator+(const BigInt& lhs, const BigInt& rhs);

/// @brief Subtracts @p rhs from @p lhs.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Difference `lhs - rhs`.
[[nodiscard]] BigInt operator-(const BigInt& lhs, const BigInt& rhs);

/// @brief Multiplies two BigInt values.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return Product `lhs * rhs`.
[[nodiscard]] BigInt operator*(const BigInt& lhs, const BigInt& rhs);

/// @brief Two's-complement bitwise AND.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return `lhs & rhs`.
[[nodiscard]] BigInt operator&(const BigInt& lhs, const BigInt& rhs);

/// @brief Two's-complement bitwise OR.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return `lhs | rhs`.
[[nodiscard]] BigInt operator|(const BigInt& lhs, const BigInt& rhs);

/// @brief Two's-complement bitwise XOR.
/// @param lhs Left operand.
/// @param rhs Right operand.
/// @return `lhs ^ rhs`.
[[nodiscard]] BigInt operator^(const BigInt& lhs, const BigInt& rhs);

/// @brief Quotient and remainder pair returned by checked_divmod() and checked_divmod_floor().
struct DivModResult {
  BigInt quotient;  ///< Division quotient.
  BigInt remainder; ///< Division remainder.
};

/// @brief Converts a BigIntError into a human-readable message.
/// @param err Error code to format.
/// @return Static string view describing @p err.
[[nodiscard]] std::string_view to_string(BigIntError err) noexcept;

} // namespace bigint

using bigint::BigInt;
using bigint::BigIntError;
using bigint::DivModResult;
} // namespace slang

#endif // SLANG_BIGINT_BIGINT_HPP
