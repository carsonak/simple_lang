/// @file
/// @brief Compares numbers of any size with the limits of integers.

#include "integer_ranges.hpp"

#include <cstdint>
#include <limits>

namespace slang::sema {

bool fits_signed_bits(const BigInt& value, std::uint32_t bits) {
  if (bits == 64) {
    static const BigInt kMin(std::numeric_limits<std::int64_t>::min());
    static const BigInt kMax(std::numeric_limits<std::int64_t>::max());
    return value >= kMin && value <= kMax;
  }
  const auto half = BigInt(2).checked_pow(static_cast<std::int64_t>(bits - 1));
  if (!half)
    return false;
  const BigInt min_val = -(*half);
  const BigInt max_val = (*half) - BigInt(1);
  return value >= min_val && value <= max_val;
}

bool fits_unsigned_bits(const BigInt& value, std::uint32_t bits) {
  if (value.is_negative())
    return false;
  if (bits == 64) {
    static const BigInt kMax = BigInt::from_u64(std::numeric_limits<std::uint64_t>::max());
    return value <= kMax;
  }
  const auto limit = BigInt(2).checked_pow(static_cast<std::int64_t>(bits));
  if (!limit)
    return false;
  return value < *limit;
}

} // namespace slang::sema
