/// @file
/// @brief Small text helpers of the test runner.

#include "text.hpp"

#include <algorithm>
#include <charconv>
#include <system_error>

namespace slang::lang_test::detail {

std::optional<int> to_number(std::string_view text)
{
    int value = 0;
    const auto [end, ec] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size())
        return std::nullopt;
    return value;
}

std::vector<std::string> words(std::string_view text)
{
    std::vector<std::string> out;
    constexpr std::string_view kSpace = " \t\r\n";
    std::size_t at = text.find_first_not_of(kSpace);
    while (at != std::string_view::npos) {
        const std::size_t end = std::min(text.find_first_of(kSpace, at), text.size());
        out.emplace_back(text.substr(at, end - at));
        at = text.find_first_not_of(kSpace, end);
    }
    return out;
}

std::vector<std::string_view> lines(std::string_view text)
{
    std::vector<std::string_view> out;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        out.push_back(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return out;
}

std::string_view trim(std::string_view text)
{
    constexpr std::string_view kSpace = " \t\r\n";
    const std::size_t first = text.find_first_not_of(kSpace);
    if (first == std::string_view::npos)
        return {};
    return text.substr(first, text.find_last_not_of(kSpace) - first + 1);
}

std::string doc_comments(std::string_view source)
{
    std::string text;
    for (std::string_view line : lines(source)) {
        line = trim(line);
        if (line.starts_with("///")) {
            line.remove_prefix(line.starts_with("/// ") ? 4 : 3);
            text += line;
        }
        text += '\n';
    }
    return text;
}

} // namespace slang::lang_test::detail
