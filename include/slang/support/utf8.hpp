/// @file
/// @brief What is UTF-8 and what is not.
#ifndef SLANG_SUPPORT_UTF8_HPP
#define SLANG_SUPPORT_UTF8_HPP

#include <cstddef>
#include <optional>
#include <string_view>

namespace slang::support {

/// @brief Finds the first byte that keeps a text from being UTF-8.
///
/// Overlong forms, surrogates and numbers past U+10FFFF are not UTF-8.
/// @param text Bytes to look at.
/// @return Where the first wrong sequence starts, or nothing for well-formed text.
[[nodiscard]] std::optional<std::size_t> find_invalid_utf8(std::string_view text);

} // namespace slang::support

#endif // SLANG_SUPPORT_UTF8_HPP
