/// @file
/// @brief Private base-10^9 limb arithmetic helpers shared across `lib/bigint/`.

#ifndef SLANG_BIGINT_INTERNAL_HPP
#define SLANG_BIGINT_INTERNAL_HPP

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vector>

#include "slang/bigint/bigint.hpp"

namespace slang::bigint {

/// @brief Base of each little-endian BigInt limb (`10^9`, 9 decimal digits).
inline constexpr std::uint32_t kBase = 1'000'000'000U;

/// @brief Number of decimal digits stored per base-10^9 limb.
inline constexpr std::size_t kBaseDigits = 9;

/// @brief Minimum limb count on both operands before switching to Karatsuba multiplication.
inline constexpr std::size_t kKaratsubaThreshold = 24;

/// @brief Internal friend helper exposing unsigned magnitude operations on BigInt limbs.
struct LimbOps {
    /// @brief Compares two normalized little-endian magnitude spans.
    /// @param a First limb span.
    /// @param b Second limb span.
    /// @return Strong ordering of `|a|` versus `|b|`.
    static std::strong_ordering
    compare_abs(std::span<const std::uint32_t> a,
                std::span<const std::uint32_t> b) noexcept;

    /// @brief Strips leading zero limbs while preserving `{0}` for zero.
    /// @param limbs Limb vector to normalize in place.
    static void trim(std::vector<std::uint32_t>& limbs) noexcept;

    /// @brief Computes `|a| + |b|` over base-10^9 limbs.
    /// @param a First magnitude span.
    /// @param b Second magnitude span.
    /// @return Normalized sum limbs.
    static std::vector<std::uint32_t>
    add_abs(std::span<const std::uint32_t> a,
            std::span<const std::uint32_t> b);

    /// @brief Computes `|a| - |b|` over base-10^9 limbs.
    /// @param a Minuend magnitude span (must satisfy `|a| >= |b|`).
    /// @param b Subtrahend magnitude span.
    /// @return Normalized difference limbs.
    static std::vector<std::uint32_t>
    sub_abs(std::span<const std::uint32_t> a,
            std::span<const std::uint32_t> b);

    /// @brief Computes `|a| * |b|` using O(N*M) schoolbook multiplication.
    /// @param a First magnitude span.
    /// @param b Second magnitude span.
    /// @return Normalized product limbs.
    static std::vector<std::uint32_t>
    mul_schoolbook(std::span<const std::uint32_t> a,
                   std::span<const std::uint32_t> b);

    /// @brief Computes `|a| * |b|` using Karatsuba divide-and-conquer above kKaratsubaThreshold.
    /// @param a First magnitude span.
    /// @param b Second magnitude span.
    /// @return Normalized product limbs.
    static std::vector<std::uint32_t>
    mul_karatsuba(std::span<const std::uint32_t> a,
                  std::span<const std::uint32_t> b);

    /// @brief Multiplies a limb span by a single 32-bit scalar.
    /// @param a Input magnitude span.
    /// @param rhs Scalar multiplier.
    /// @return Normalized product limbs.
    static std::vector<std::uint32_t>
    mul_small(std::span<const std::uint32_t> a, std::uint32_t rhs);

    /// @brief Adds a single 32-bit scalar to @p limbs in place.
    /// @param limbs Target limb vector updated in place.
    /// @param rhs Scalar addend.
    static void add_small_inplace(std::vector<std::uint32_t>& limbs,
                                  std::uint32_t rhs);

    /// @brief Divides a limb span by a non-zero single-limb divisor @p d.
    /// @param a Dividend magnitude span.
    /// @param d Non-zero 32-bit divisor.
    /// @return Pair `{quotient_limbs, remainder}`.
    static std::pair<std::vector<std::uint32_t>, std::uint32_t>
    divmod_small(std::span<const std::uint32_t> a, std::uint32_t d);

    /// @brief Divides two magnitudes using normalized Knuth Algorithm D.
    /// @param u Dividend magnitude span.
    /// @param v Non-zero divisor magnitude span.
    /// @return Pair `{quotient_limbs, remainder_limbs}`.
    static std::pair<std::vector<std::uint32_t>, std::vector<std::uint32_t>>
    divmod_abs(std::span<const std::uint32_t> u,
               std::span<const std::uint32_t> v);

    /// @brief Constructs a normalized BigInt from raw limbs and a sign bit.
    /// @param limbs Little-endian base-10^9 limbs.
    /// @param negative Sign flag (`false` is forced if magnitude is zero).
    /// @return Normalized BigInt.
    static BigInt make(std::vector<std::uint32_t> limbs, bool negative) noexcept
    {
        return BigInt(std::move(limbs), negative);
    }

    /// @brief Exposes read-only limb access for internal BigInt modules.
    /// @param v Source BigInt.
    /// @return Read-only span of limbs.
    static std::span<const std::uint32_t> limbs_of(const BigInt& v) noexcept
    {
        return v.limbs_;
    }

    /// @brief Exposes the internal sign flag for internal BigInt modules.
    /// @param v Source BigInt.
    /// @return `true` if @p v is negative.
    static bool is_neg(const BigInt& v) noexcept { return v.is_negative_; }
};

} // namespace slang::bigint

#endif // SLANG_BIGINT_INTERNAL_HPP
