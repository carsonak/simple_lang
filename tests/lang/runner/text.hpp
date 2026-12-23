/// @file
/// @brief Small text helpers of the test runner, shared by its files.

#ifndef SLANG_TESTS_LANG_RUNNER_TEXT_HPP
#define SLANG_TESTS_LANG_RUNNER_TEXT_HPP

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slang::lang_test::detail {

/// @brief Reads a whole number.
/// @param text Digits.
/// @return The number, or `std::nullopt` when @p text is anything else.
std::optional<int> to_number(std::string_view text);

/// @brief Splits a text at white space.
/// @param text Text to split.
/// @return The words.
std::vector<std::string> words(std::string_view text);

/// @brief Splits a text into lines.
/// @param text Text to split.
/// @return The lines, without their ends.
std::vector<std::string_view> lines(std::string_view text);

/// @brief Removes white space at both ends.
/// @param text Text to trim.
/// @return The part between.
std::string_view trim(std::string_view text);

/// @brief Keeps only the text of `///` comments, on the same lines.
/// @param source A simple_lang file.
/// @return Markdown with an empty line for every line of code.
std::string doc_comments(std::string_view source);

} // namespace slang::lang_test::detail

#endif // SLANG_TESTS_LANG_RUNNER_TEXT_HPP
