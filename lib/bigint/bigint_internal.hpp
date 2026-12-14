/// @file
/// @brief Private base-2^64 limb arithmetic helpers shared across `lib/bigint/`.

#ifndef SLANG_BIGINT_INTERNAL_HPP
#define SLANG_BIGINT_INTERNAL_HPP

#include <bit>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "slang/bigint/bigint.hpp"

namespace slang::bigint {

/// @brief 128-bit unsigned accumulator type used for carry-free base-2^64 arithmetic.
#if defined(__SIZEOF_INT128__)
__extension__ using u128 = unsigned __int128;
#else
#error "slang::bigint requires 128-bit unsigned integer support on 64-bit targets"
#endif

/// @brief Minimum limb count on both operands before switching to Karatsuba multiplication.
inline constexpr std::size_t kKaratsubaThreshold = 32;

/// @brief Minimum divisor limb count before switching from Knuth Algorithm D to Burnikel-Ziegler division.
inline constexpr std::size_t kBurnikelZieglerThreshold = 48;

/// @brief Internal friend helper exposing unsigned base-2^64 magnitude operations on BigInt limbs.
struct LimbOps {
    /// @brief Strips leading zero limbs while preserving `{0}` for zero.
    /// @param limbs Limb vector to normalize in place.
    static void trim(std::vector<std::uint64_t>& limbs) noexcept;

    /// @brief Compares two normalized little-endian base-2^64 magnitude spans.
    /// @param a First limb span.
    /// @param b Second limb span.
    /// @return Strong ordering of `|a|` versus `|b|`.
    static std::strong_ordering
    compare_abs(std::span<const std::uint64_t> a,
                std::span<const std::uint64_t> b) noexcept;

    /// @brief Computes `|a| + |b|` over base-2^64 limbs.
    /// @param a First magnitude span.
    /// @param b Second magnitude span.
    /// @return Normalized sum limbs.
    static std::vector<std::uint64_t>
    add_abs(std::span<const std::uint64_t> a,
            std::span<const std::uint64_t> b);

    /// @brief Computes `|a| - |b|` over base-2^64 limbs (`|a| >= |b|`).
    /// @param a Minuend magnitude span.
    /// @param b Subtrahend magnitude span.
    /// @return Normalized difference limbs.
    static std::vector<std::uint64_t>
    sub_abs(std::span<const std::uint64_t> a,
            std::span<const std::uint64_t> b);

    /// @brief Adds a single 64-bit scalar to @p limbs in place.
    /// @param limbs Target limb vector updated in place.
    /// @param rhs Scalar addend.
    static void add_small_inplace(std::vector<std::uint64_t>& limbs,
                                  std::uint64_t rhs);

    /// @brief Multiplies a limb span by a single 64-bit scalar.
    /// @param a Input magnitude span.
    /// @param rhs Scalar multiplier.
    /// @return Normalized product limbs.
    static std::vector<std::uint64_t>
    mul_small(std::span<const std::uint64_t> a, std::uint64_t rhs);

    /// @brief Computes `|a| * |b|` using O(N*M) base-2^64 schoolbook multiplication.
    /// @param a First magnitude span.
    /// @param b Second magnitude span.
    /// @return Normalized product limbs.
    static std::vector<std::uint64_t>
    mul_schoolbook(std::span<const std::uint64_t> a,
                   std::span<const std::uint64_t> b);

    /// @brief Computes `|a| * |b|` using Karatsuba divide-and-conquer above kKaratsubaThreshold.
    /// @param a First magnitude span.
    /// @param b Second magnitude span.
    /// @return Normalized product limbs.
    static std::vector<std::uint64_t>
    mul_karatsuba(std::span<const std::uint64_t> a,
                  std::span<const std::uint64_t> b);

    /// @brief Shifts an unsigned limb span left by @p bits bit positions.
    /// @param a Input magnitude span.
    /// @param bits Number of bits to shift left.
    /// @return Normalized shifted limbs.
    static std::vector<std::uint64_t>
    shl_bits(std::span<const std::uint64_t> a, std::size_t bits);

    /// @brief Shifts an unsigned limb span right by @p bits bit positions (floor division by `2^bits`).
    /// @param a Input magnitude span.
    /// @param bits Number of bits to shift right.
    /// @return Normalized shifted limbs.
    static std::vector<std::uint64_t>
    shr_bits(std::span<const std::uint64_t> a, std::size_t bits);

    /// @brief Divides a limb span by a non-zero single 64-bit limb @p d.
    /// @param a Dividend magnitude span.
    /// @param d Non-zero 64-bit divisor.
    /// @return Pair `{quotient_limbs, remainder}`.
    static std::pair<std::vector<std::uint64_t>, std::uint64_t>
    divmod_small(std::span<const std::uint64_t> a, std::uint64_t d);

    /// @brief Divides two magnitudes using normalized Knuth Algorithm D over base-2^64.
    /// @param u Dividend magnitude span.
    /// @param v Non-zero divisor magnitude span.
    /// @return Pair `{quotient_limbs, remainder_limbs}`.
    static std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
    divmod_knuth(std::span<const std::uint64_t> u,
                 std::span<const std::uint64_t> v);

    /// @brief Divides two large magnitudes using textbook Burnikel-Ziegler recursive division.
    /// @param u Dividend magnitude span.
    /// @param v Non-zero divisor magnitude span.
    /// @return Pair `{quotient_limbs, remainder_limbs}`.
    static std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
    divmod_bz(std::span<const std::uint64_t> u,
              std::span<const std::uint64_t> v);

    /// @brief Dispatches unsigned division to single-limb, Knuth Algorithm D, or Burnikel-Ziegler.
    /// @param u Dividend magnitude span.
    /// @param v Non-zero divisor magnitude span.
    /// @return Pair `{quotient_limbs, remainder_limbs}`.
    static std::pair<std::vector<std::uint64_t>, std::vector<std::uint64_t>>
    divmod_abs(std::span<const std::uint64_t> u,
               std::span<const std::uint64_t> v);

    /// @brief Constructs a normalized SVO-aware BigInt from raw base-2^64 limbs and a sign bit.
    /// @param limbs Little-endian base-2^64 limbs.
    /// @param negative Sign flag (`false` forced when zero).
    /// @return Normalized BigInt.
    static BigInt make(std::vector<std::uint64_t> limbs, bool negative) noexcept
    {
        return BigInt(std::move(limbs), negative);
    }

    /// @brief Exposes read-only base-2^64 limb span for internal modules.
    /// @param v Source BigInt.
    /// @return Read-only span of limbs.
    static std::span<const std::uint64_t> limbs_of(const BigInt& v) noexcept
    {
        return v.limbs_span();
    }

    /// @brief Exposes the internal sign flag for internal modules.
    /// @param v Source BigInt.
    /// @return `true` if @p v is negative.
    static bool is_neg(const BigInt& v) noexcept { return v.is_negative_; }
};

} // namespace slang::bigint

#endif // SLANG_BIGINT_INTERNAL_HPP
