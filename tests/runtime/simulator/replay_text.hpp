/// @file
/// @brief Reading the parts of the texts that name a run.
#ifndef SLANG_TESTS_SIMULATOR_REPLAY_TEXT_HPP
#define SLANG_TESTS_SIMULATOR_REPLAY_TEXT_HPP

#include <charconv>
#include <string_view>
#include <system_error>

namespace slang::rt::sim {

/// @brief Removes an expected word from the front of a text.
/// @param text Shortened when it begins with @p word.
/// @param word The expected word.
/// @return Whether it was there.
inline bool skip_word(std::string_view& text, std::string_view word)
{
    if (!text.starts_with(word))
        return false;
    text.remove_prefix(word.size());
    return true;
}

/// @brief Removes a decimal number from the front of a text.
/// @tparam Number An unsigned type.
/// @param text Shortened by the number.
/// @param number Receives it.
/// @return Whether there was one that fits.
template <class Number>
bool read_number(std::string_view& text, Number& number)
{
    const auto [end, error] =
        std::from_chars(text.data(), text.data() + text.size(), number);
    if (error != std::errc{})
        return false;
    text.remove_prefix(static_cast<std::size_t>(end - text.data()));
    return true;
}

} // namespace slang::rt::sim

#endif // SLANG_TESTS_SIMULATOR_REPLAY_TEXT_HPP
