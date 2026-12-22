/// @file
/// @brief Reads and applies the matrix of a language test.

#include "matrix.hpp"
#include "text.hpp"

#include <algorithm>
#include <format>
#include <ranges>
#include <set>
#include <string_view>

namespace slang::lang_test {

using detail::to_number;

namespace {

/// @brief The values that one line gives for each key.
struct Axes {
    std::vector<std::optional<int>> workers{std::nullopt};
    std::vector<std::optional<bool>> monitor{std::nullopt};
    std::vector<std::optional<int>> seeds{std::nullopt};
    /// Both ends: unoptimised code, and code in which most has been moved.
    std::vector<int> levels{0, 3};
};

/// @brief Reads the values of one key.
/// @tparam T Type of a value.
/// @param text Values with commas between them.
/// @param read Reads one value; gives an empty optional for a wrong one.
/// @param out Receives the values in place of its own.
/// @return `false` when a value is wrong.
template <typename T, typename Read>
bool read_values(std::string_view text, Read read, std::vector<T>& out)
{
    out.clear();
    for (const auto part : std::views::split(text, ',')) {
        const auto value = read(std::string_view(part));
        if (!value)
            return false;
        out.push_back(*value);
    }
    return !out.empty();
}

/// @brief Reads a number that is not too small.
/// @param text Digits.
/// @param least Smallest number allowed.
/// @return The number, or `std::nullopt`.
std::optional<int> number_from(std::string_view text, int least)
{
    const auto number = to_number(text);
    return number && *number >= least ? number : std::nullopt;
}

/// @brief Reads `on` or `off`.
/// @param text Word to read.
/// @return Whether it is `on`, or `std::nullopt` for another word.
std::optional<bool> on_or_off(std::string_view text)
{
    if (text == "on" || text == "off")
        return text == "on";
    return std::nullopt;
}

/// @brief Reads one part of a line, such as `workers=1,2`.
/// @param part Part to read.
/// @param axes Receives the values.
/// @return Nothing, or what is wrong with it.
std::expected<void, std::string> read_part(std::string_view part, Axes& axes)
{
    const std::size_t equals = part.find('=');
    const std::string_view key = part.substr(0, equals);
    const std::string_view text =
        equals == std::string_view::npos ? std::string_view{} : part.substr(equals + 1);
    const auto from = [](int least) {
        return [least](std::string_view value) { return number_from(value, least); };
    };
    bool is_right = false;
    if (key == "workers") {
        is_right = read_values(text, from(1), axes.workers);
    } else if (key == "monitor") {
        is_right = read_values(text, on_or_off, axes.monitor);
    } else if (key == "seed") {
        is_right = read_values(text, from(1), axes.seeds);
    } else if (key == "level") {
        is_right = read_values(text, from(0), axes.levels) &&
                   std::ranges::max(axes.levels) <= 3;
    } else {
        return std::unexpected(std::format(
            "'matrix' has workers=, monitor=, seed=, and level=, not '{}'", part));
    }
    if (!is_right)
        return std::unexpected(std::format("wrong values in '{}'", part));
    return {};
}

} // namespace

std::expected<void, std::string>
add_matrix_line(std::span<const std::string> parts, std::vector<Setting>& matrix)
{
    Axes axes;
    std::set<std::string_view> keys;
    for (const std::string_view part : parts) {
        if (auto read = read_part(part, axes); !read)
            return read;
        if (!keys.insert(part.substr(0, part.find('='))).second)
            return std::unexpected(std::format("'{}' repeats a key", part));
    }
    for (const int level : axes.levels)
        for (const auto& workers : axes.workers)
            for (const auto& monitor : axes.monitor)
                for (const auto& seed : axes.seeds) {
                    const Setting setting{.workers = workers,
                                          .monitor = monitor,
                                          .seed = seed,
                                          .level = level};
                    if (!std::ranges::contains(matrix, setting))
                        matrix.push_back(setting);
                }
    return {};
}

std::string describe(const Setting& setting)
{
    std::string text;
    const auto add = [&text](std::string_view key, std::string_view value) {
        text += std::format("{}{}={}", text.empty() ? "" : " ", key, value);
    };
    if (setting.workers)
        add("workers", std::to_string(*setting.workers));
    if (setting.monitor)
        add("monitor", *setting.monitor ? "on" : "off");
    if (setting.seed)
        add("seed", std::to_string(*setting.seed));
    return text;
}

std::vector<std::string> environment(const Setting& setting)
{
    // A name alone removes the variable.
    const auto number = [](std::string name, std::optional<int> value) {
        return value ? std::format("{}={}", name, *value) : name;
    };
    return {
        number("SLANG_WORKERS", setting.workers),
        setting.monitor.value_or(true) ? "SLANG_NO_MONITOR" : "SLANG_NO_MONITOR=1",
        number("SLANG_SCHED_SEED", setting.seed),
    };
}

} // namespace slang::lang_test
