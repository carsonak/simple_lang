/// @file
/// @brief Makes valid format specifiers, such as the `:>08.3f` of `{x:>08.3f}`.

#ifndef SLANG_TESTS_FUZZ_SPECIFIERS_HPP
#define SLANG_TESTS_FUZZ_SPECIFIERS_HPP

#include "generator.hpp"

#include <cstdint>
#include <string>

namespace slang::fuzz {

/// @brief What decides which specifiers a value takes.
enum class Formatted : std::uint8_t {
  Integer,
  Fraction,
  Other
};

/// @brief Makes a specifier that fits a value.
/// @param choices Decides what is in it.
/// @param value Kind of the value.
/// @return Text that begins with a colon, or nothing.
[[nodiscard]] std::string make_specifier(Choices& choices, Formatted value);

} // namespace slang::fuzz

#endif // SLANG_TESTS_FUZZ_SPECIFIERS_HPP
