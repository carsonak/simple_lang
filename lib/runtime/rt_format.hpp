/// @file
/// @brief What the files of the runtime that write numbers share.

#ifndef SLANG_LIB_RUNTIME_RT_FORMAT_HPP
#define SLANG_LIB_RUNTIME_RT_FORMAT_HPP

#include "slang/runtime/rt_types.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace slang::runtime {

/// @brief Appends bytes to a String.
/// @param out String to extend.
/// @param text Bytes, which are no part of @p out.
void append(SlangString& out, std::string_view text);

/// @brief Appends a number with its sign, prefix, and padding.
/// @param out Receives the text.
/// @param is_negative Whether a minus sign goes first.
/// @param digits The number without a sign.
/// @param radix Base of @p digits, which decides about the prefix.
/// @param spec How to show it, or null.
/// @param has_digits `false` for `inf` and `nan`, which zeros cannot fill.
void append_number(SlangString& out, bool is_negative, std::string_view digits, int radix,
                   const SlangFmtSpec* spec, bool has_digits = true);

/// Bytes that write_shortest() needs at most.
inline constexpr std::size_t kShortestRoom = 32;

/// @brief Writes the fewest digits that read back as the same number.
///
/// Numbers below 0.0001 and from 10^16 up get an exponent, as in Python: `1e+16`.
/// @param value Number from zero up; `inf` and `nan` are possible.
/// @param out Receives the text.
/// @return Number of bytes written.
std::size_t write_shortest(double value, std::span<char, kShortestRoom> out);

/// @brief The same for an `f32`, which needs fewer digits: `0.1`, not `0.10000000149011612`.
/// @param value Number from zero up; `inf` and `nan` are possible.
/// @param out Receives the text.
/// @return Number of bytes written.
std::size_t write_shortest(float value, std::span<char, kShortestRoom> out);

/// @brief Returns the base that an integer is shown in.
/// @param spec How to show it, or null.
/// @return 2, 8, 10, 16, or 62.
int radix_of(const SlangFmtSpec* spec);

} // namespace slang::runtime

#endif // SLANG_LIB_RUNTIME_RT_FORMAT_HPP
