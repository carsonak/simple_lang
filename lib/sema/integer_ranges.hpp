/// @file
/// @brief Which numbers an integer of a given width holds.
#ifndef SLANG_LIB_SEMA_INTEGER_RANGES_HPP
#define SLANG_LIB_SEMA_INTEGER_RANGES_HPP

#include "slang/bigint/bigint.hpp"

#include <cstdint>

namespace slang::sema {

/// @brief Tests whether @p value fits inside a signed `bits`-bit two's-complement integer.
/// @param value Exact BigInt literal value.
/// @param bits Bit width (`1..65535`).
/// @return `true` if `-2^(bits-1) <= value <= 2^(bits-1) - 1`.
[[nodiscard]] bool fits_signed_bits(const BigInt& value, std::uint32_t bits);

/// @brief Tests whether @p value fits inside an unsigned `bits`-bit integer.
/// @param value Exact BigInt literal value.
/// @param bits Bit width (`1..65535`).
/// @return `true` if `0 <= value <= 2^bits - 1`.
[[nodiscard]] bool fits_unsigned_bits(const BigInt& value, std::uint32_t bits);

} // namespace slang::sema

#endif // SLANG_LIB_SEMA_INTEGER_RANGES_HPP
