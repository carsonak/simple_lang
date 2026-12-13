#ifndef SLANG_BIGINT_BIGINT_HPP
#define SLANG_BIGINT_BIGINT_HPP

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace slang::bigint {

/// Error codes returned by fallible BigInt operations (-fno-exceptions).
enum class BigIntError : std::uint8_t {
    InvalidFormat,
    InvalidRadix,
    DivisionByZero,
    NegativeExponent,
};

struct DivModResult;

/// Arbitrary-precision signed integer backed by base-10^9 limbs.
class BigInt {
public:
    BigInt() noexcept;
    explicit BigInt(std::int64_t value);

    [[nodiscard]] static BigInt from_u64(std::uint64_t value);

    /// Parses decimal or prefixed integers (0b=2, 0o=8, 0x=16, 0z=62).
    [[nodiscard]] static std::expected<BigInt, BigIntError>
    parse(std::string_view text);

    /// Parses an integer in explicit radix 2..62 ([0-9A-Z] for 11..36,
    /// [0-9A-Za-z] for 37..62).
    [[nodiscard]] static std::expected<BigInt, BigIntError>
    parse_radix(std::string_view text, int radix);

    [[nodiscard]] std::string to_string() const;
    [[nodiscard]] std::expected<std::string, BigIntError>
    to_string(int radix) const;

    [[nodiscard]] bool is_zero() const noexcept;
    [[nodiscard]] bool is_negative() const noexcept { return is_negative_; }
    [[nodiscard]] std::size_t limb_count() const noexcept
    {
        return limbs_.size();
    }

    [[nodiscard]] BigInt abs() const;
    [[nodiscard]] BigInt operator+() const;
    [[nodiscard]] BigInt operator-() const;

    [[nodiscard]] BigInt shift_left_limbs(std::size_t count) const;
    [[nodiscard]] BigInt shift_right_limbs(std::size_t count) const;

    BigInt& operator+=(const BigInt& rhs);
    BigInt& operator-=(const BigInt& rhs);
    BigInt& operator*=(const BigInt& rhs);

    friend BigInt operator+(const BigInt& lhs, const BigInt& rhs);
    friend BigInt operator-(const BigInt& lhs, const BigInt& rhs);
    friend BigInt operator*(const BigInt& lhs, const BigInt& rhs);

    /// Truncated-toward-zero division & remainder (a == q*b + r).
    [[nodiscard]] std::expected<DivModResult, BigIntError>
    checked_divmod(const BigInt& divisor) const;

    /// Floored division & remainder (remainder matches sign of divisor).
    [[nodiscard]] std::expected<DivModResult, BigIntError>
    checked_divmod_floor(const BigInt& divisor) const;

    [[nodiscard]] std::expected<BigInt, BigIntError>
    checked_div(const BigInt& divisor) const;
    [[nodiscard]] std::expected<BigInt, BigIntError>
    checked_mod(const BigInt& divisor) const;
    [[nodiscard]] std::expected<BigInt, BigIntError>
    checked_pow(std::int64_t exponent) const;

    friend bool operator==(const BigInt& lhs, const BigInt& rhs) noexcept;
    friend std::strong_ordering operator<=>(const BigInt& lhs,
                                            const BigInt& rhs) noexcept;

    friend bool operator==(const BigInt& lhs, std::int64_t rhs);
    friend std::strong_ordering operator<=>(const BigInt& lhs,
                                            std::int64_t rhs);

private:
    friend struct LimbOps;

    BigInt(std::vector<std::uint32_t> limbs, bool negative) noexcept;
    void normalize() noexcept;

    std::vector<std::uint32_t> limbs_;
    bool is_negative_ = false;
};

[[nodiscard]] BigInt operator+(const BigInt& lhs, const BigInt& rhs);
[[nodiscard]] BigInt operator-(const BigInt& lhs, const BigInt& rhs);
[[nodiscard]] BigInt operator*(const BigInt& lhs, const BigInt& rhs);

/// Quotient and remainder pair returned by checked_divmod*.
struct DivModResult {
    BigInt quotient;
    BigInt remainder;
};

[[nodiscard]] std::string_view to_string(BigIntError err) noexcept;

} // namespace slang::bigint

namespace slang {
using bigint::BigInt;
using bigint::BigIntError;
using bigint::DivModResult;
} // namespace slang

#endif // SLANG_BIGINT_BIGINT_HPP
