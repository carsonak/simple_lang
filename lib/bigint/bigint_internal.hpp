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

inline constexpr std::uint32_t kBase = 1'000'000'000U;
inline constexpr std::size_t kBaseDigits = 9;
inline constexpr std::size_t kKaratsubaThreshold = 24;

struct LimbOps {
    static std::strong_ordering
    compare_abs(std::span<const std::uint32_t> a,
                std::span<const std::uint32_t> b) noexcept;

    static void trim(std::vector<std::uint32_t>& limbs) noexcept;

    static std::vector<std::uint32_t>
    add_abs(std::span<const std::uint32_t> a,
            std::span<const std::uint32_t> b);

    /// Computes |a| - |b|, requiring |a| >= |b|.
    static std::vector<std::uint32_t>
    sub_abs(std::span<const std::uint32_t> a,
            std::span<const std::uint32_t> b);

    static std::vector<std::uint32_t>
    mul_schoolbook(std::span<const std::uint32_t> a,
                   std::span<const std::uint32_t> b);

    static std::vector<std::uint32_t>
    mul_karatsuba(std::span<const std::uint32_t> a,
                  std::span<const std::uint32_t> b);

    static std::vector<std::uint32_t>
    mul_small(std::span<const std::uint32_t> a, std::uint32_t rhs);

    static void add_small_inplace(std::vector<std::uint32_t>& limbs,
                                  std::uint32_t rhs);

    static std::pair<std::vector<std::uint32_t>, std::uint32_t>
    divmod_small(std::span<const std::uint32_t> a, std::uint32_t d);

    static std::pair<std::vector<std::uint32_t>, std::vector<std::uint32_t>>
    divmod_abs(std::span<const std::uint32_t> u,
               std::span<const std::uint32_t> v);

    static BigInt make(std::vector<std::uint32_t> limbs, bool negative) noexcept
    {
        return BigInt(std::move(limbs), negative);
    }

    static std::span<const std::uint32_t> limbs_of(const BigInt& v) noexcept
    {
        return v.limbs_;
    }

    static bool is_neg(const BigInt& v) noexcept { return v.is_negative_; }
};

} // namespace slang::bigint

#endif // SLANG_BIGINT_INTERNAL_HPP
