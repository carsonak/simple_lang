/// @file
/// @brief `std::format` with its engine compiled once instead of in every file.

#ifndef SLANG_SUPPORT_FORMAT_HPP
#define SLANG_SUPPORT_FORMAT_HPP

#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace slang::support {

/// @brief Formats @p args as @p text describes.
/// @param text Format string, already checked against the arguments.
/// @param args Type-erased arguments.
/// @return The formatted text.
[[nodiscard]] std::string vformat(std::string_view text,
                                  std::format_args args);

/// @brief Formats like `std::format`, with the same checks while compiling.
/// @note `std::format` is inline: each file that calls it compiles the code for
///       every type that can be formatted, which took 40% of its build time.
/// @param text Format string.
/// @param args Values for its placeholders.
/// @return The formatted text.
template <typename... Args>
[[nodiscard]] std::string format(std::format_string<Args...> text,
                                 Args&&... args)
{
    // Qualified, or a std::string argument would find std::vformat as well.
    return support::vformat(text.get(), std::make_format_args(args...));
}

} // namespace slang::support

#endif // SLANG_SUPPORT_FORMAT_HPP
