/// @file
/// @brief Arbitrary-precision signed integer (`slang::BigInt`) public API.

#ifndef SLANG_BIGINT_BIGINT_HPP
#define SLANG_BIGINT_BIGINT_HPP

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace slang {
/// @brief Arbitrary-precision integer arithmetic subsystem.
namespace bigint {

/// @brief Error codes returned by fallible BigInt operations (`-fno-exceptions`).
enum class BigIntError : std::uint8_t {
    InvalidFormat,    ///< Malformed numeric literal, prefix, or separator placement.
    InvalidRadix,     ///< Requested radix is outside the supported `[2, 62]` range.
    DivisionByZero,   ///< Attempted division or modulo by zero.
    NegativeExponent, ///< Attempted integer exponentiation with a negative exponent.
};

struct DivModResult;

/// @brief Arbitrary-precision signed integer backed by base-10^9 limbs.
/// @invariant `limbs_` is never empty, has no leading zero limbs except `{0}`,
///            and `is_negative_` is always `false` when the value is zero.
class BigInt {
public:
    /// @brief Constructs a BigInt representing `0`.
    BigInt() noexcept;

    /// @brief Constructs a BigInt from a signed 64-bit integer.
    /// @param value Initial signed integer value.
    explicit BigInt(std::int64_t value);

    /// @brief Constructs a non-negative BigInt from an unsigned 64-bit integer.
    /// @param value Initial unsigned integer value.
    /// @return BigInt holding @p value.
    [[nodiscard]] static BigInt from_u64(std::uint64_t value);

    /// @brief Parses a decimal or prefixed integer literal (`0b`, `0o`, `0x`, `0z`).
    /// @param text Input string with optional leading `+`/`-` and `_` digit separators.
    /// @return Parsed BigInt on success, or BigIntError::InvalidFormat.
    /// @note `0x`/`0X` accepts `[0-9A-Fa-f]`; `0z`/`0Z` parses base 62 (`[0-9A-Za-z]`).
    [[nodiscard]] static std::expected<BigInt, BigIntError>
    parse(std::string_view text);

    /// @brief Parses an integer in an explicit radix in `[2, 62]`.
    /// @param text Input digits with optional leading `+`/`-` and `_` separators.
    /// @param radix Base in `[2, 62]` (`[0-9A-Z]` for `11..36`, `[0-9A-Za-z]` for `37..62`).
    /// @return Parsed BigInt, BigIntError::InvalidRadix, or BigIntError::InvalidFormat.
    [[nodiscard]] static std::expected<BigInt, BigIntError>
    parse_radix(std::string_view text, int radix);

    /// @brief Formats the integer as a base-10 string.
    /// @return Decimal representation with leading `'-'` if negative.
    [[nodiscard]] std::string to_string() const;

    /// @brief Formats the integer in any radix in `[2, 62]`.
    /// @param radix Target base using `[0-9A-Za-z]`.
    /// @return Formatted string on success, or BigIntError::InvalidRadix.
    [[nodiscard]] std::expected<std::string, BigIntError>
    to_string(int radix) const;

    /// @brief Checks whether this value equals zero.
    /// @return `true` if the value is zero.
    [[nodiscard]] bool is_zero() const noexcept;

    /// @brief Checks whether this value is strictly negative.
    /// @return `true` if less than zero (`false` for zero).
    [[nodiscard]] bool is_negative() const noexcept { return is_negative_; }

    /// @brief Returns the number of base-10^9 limbs currently stored.
    /// @return Limb count (always at least `1`).
    [[nodiscard]] std::size_t limb_count() const noexcept
    {
        return limbs_.size();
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

    /// @brief Multiplies by `(10^9)^count` by prepending zero limbs.
    /// @param count Number of base-10^9 limbs to shift left.
    /// @return Left-shifted BigInt preserving sign for non-zero values.
    [[nodiscard]] BigInt shift_left_limbs(std::size_t count) const;

    /// @brief Divides by `(10^9)^count` (truncated toward zero) by dropping low limbs.
    /// @param count Number of base-10^9 limbs to shift right.
    /// @return Right-shifted BigInt (`0` if `count >= limb_count()`).
    [[nodiscard]] BigInt shift_right_limbs(std::size_t count) const;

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

    /// @brief Performs truncated-toward-zero division and remainder (`a == q*b + r`).
    /// @param divisor Non-zero divisor.
    /// @return Quotient and remainder (remainder keeps dividend's sign), or BigIntError::DivisionByZero.
    [[nodiscard]] std::expected<DivModResult, BigIntError>
    checked_divmod(const BigInt& divisor) const;

    /// @brief Performs floored division and remainder (`a == q*b + r`).
    /// @param divisor Non-zero divisor.
    /// @return Quotient and remainder (remainder keeps divisor's sign), or BigIntError::DivisionByZero.
    [[nodiscard]] std::expected<DivModResult, BigIntError>
    checked_divmod_floor(const BigInt& divisor) const;

    /// @brief Performs truncated-toward-zero division.
    /// @param divisor Non-zero divisor.
    /// @return Truncated quotient, or BigIntError::DivisionByZero.
    [[nodiscard]] std::expected<BigInt, BigIntError>
    checked_div(const BigInt& divisor) const;

    /// @brief Computes the truncated-division remainder.
    /// @param divisor Non-zero divisor.
    /// @return Remainder matching dividend sign, or BigIntError::DivisionByZero.
    [[nodiscard]] std::expected<BigInt, BigIntError>
    checked_mod(const BigInt& divisor) const;

    /// @brief Raises `*this` to a non-negative integer power (`0^0 == 1`, `0^n == 0`).
    /// @param exponent Non-negative exponent.
    /// @return Result of exponentiation by squaring, or BigIntError::NegativeExponent.
    [[nodiscard]] std::expected<BigInt, BigIntError>
    checked_pow(std::int64_t exponent) const;

    /// @brief Compares two BigInt values for equality.
    /// @param lhs Left operand.
    /// @param rhs Right operand.
    /// @return `true` if both values are equal.
    friend bool operator==(const BigInt& lhs, const BigInt& rhs) noexcept;

    /// @brief Three-way orders two BigInt values.
    /// @param lhs Left operand.
    /// @param rhs Right operand.
    /// @return Strong ordering result.
    friend std::strong_ordering operator<=>(const BigInt& lhs,
                                            const BigInt& rhs) noexcept;

    /// @brief Compares a BigInt with a signed 64-bit integer for equality.
    /// @param lhs Left BigInt operand.
    /// @param rhs Right integer operand.
    /// @return `true` if equal.
    friend bool operator==(const BigInt& lhs, std::int64_t rhs);

    /// @brief Three-way orders a BigInt against a signed 64-bit integer.
    /// @param lhs Left BigInt operand.
    /// @param rhs Right integer operand.
    /// @return Strong ordering result.
    friend std::strong_ordering operator<=>(const BigInt& lhs,
                                            std::int64_t rhs);

private:
    friend struct LimbOps;

    BigInt(std::vector<std::uint32_t> limbs, bool negative) noexcept;
    void normalize() noexcept;

    std::vector<std::uint32_t> limbs_;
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
