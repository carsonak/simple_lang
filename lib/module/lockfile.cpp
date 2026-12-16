/// @file
/// @brief Implementation of slang::module `slang.lock` lockfile parser.

#include "slang/module/lockfile.hpp"

#include "slang/support/format.hpp"

#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>

namespace slang::module {

namespace {

/// @brief Trims leading and trailing ASCII whitespace from @p sv.
/// @param sv Input view.
/// @return Trimmed view.
std::string_view trim(std::string_view sv) noexcept
{
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())))
        sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())))
        sv.remove_suffix(1);
    return sv;
}

/// @brief Strips a trailing `# ...` comment outside double-quoted strings.
/// @param line Single TOML line.
/// @return Line view without trailing comment.
std::string_view strip_comment(std::string_view line) noexcept
{
    bool in_quote = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '"' && (i == 0 || line[i - 1] != '\\'))
            in_quote = !in_quote;
        else if (line[i] == '#' && !in_quote)
            return line.substr(0, i);
    }
    return line;
}

/// @brief Parses a double-quoted TOML string value.
/// @param raw Trimmed value slice.
/// @return Unquoted string, or error if malformed.
std::expected<std::string, std::string> parse_quoted(std::string_view raw)
{
    if (raw.size() < 2 || raw.front() != '"' || raw.back() != '"')
        return std::unexpected(
            support::format("expected quoted string, got '{}'", raw));
    return std::string(raw.substr(1, raw.size() - 2));
}

/// @brief Parses a TOML inline string array (`["a", "b"]`).
/// @param raw Trimmed array slice.
/// @return Vector of unquoted strings, or error if malformed.
std::expected<std::vector<std::string>, std::string>
parse_string_array(std::string_view raw)
{
    if (raw.size() < 2 || raw.front() != '[' || raw.back() != ']')
        return std::unexpected(
            support::format("expected string array '[...]', got '{}'", raw));

    std::string_view body = trim(raw.substr(1, raw.size() - 2));
    std::vector<std::string> out;
    while (!body.empty()) {
        if (body.front() != '"')
            return std::unexpected(
                support::format("expected quoted element in array: '{}'", body));
        const std::size_t close = body.find('"', 1);
        if (close == std::string_view::npos)
            return std::unexpected(std::string("unterminated string in array"));
        out.emplace_back(body.substr(1, close - 1));
        body = trim(body.substr(close + 1));
        if (!body.empty()) {
            if (body.front() != ',')
                return std::unexpected(
                    support::format("expected ',' in array near '{}'", body));
            body = trim(body.substr(1));
        }
    }
    return out;
}

} // namespace

std::expected<Lockfile, std::string> parse_lockfile(std::string_view content)
{
    Lockfile lock;
    LockPackage* current_pkg = nullptr;
    std::size_t line_no = 0;
    std::size_t pos = 0;

    while (pos <= content.size()) {
        ++line_no;
        const std::size_t nl = content.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? content.substr(pos)
                                    : content.substr(pos, nl - pos);
        line = trim(strip_comment(line));

        if (!line.empty()) {
            if (line == "[[package]]") {
                lock.packages.emplace_back();
                current_pkg = &lock.packages.back();
            } else {
                const std::size_t eq = line.find('=');
                if (eq == std::string_view::npos) {
                    return std::unexpected(support::format(
                        "slang.lock:{}: expected 'key = value'", line_no));
                }
                const std::string_view key = trim(line.substr(0, eq));
                const std::string_view val = trim(line.substr(eq + 1));

                if (current_pkg == nullptr) {
                    if (key == "version") {
                        std::uint32_t v = 0;
                        const auto [ptr, ec] = std::from_chars(
                            val.data(), val.data() + val.size(), v);
                        if (ec != std::errc{} ||
                            ptr != val.data() + val.size()) {
                            return std::unexpected(support::format(
                                "slang.lock:{}: invalid integer version '{}'",
                                line_no, val));
                        }
                        lock.version = v;
                    } else {
                        return std::unexpected(support::format(
                            "slang.lock:{}: unexpected top-level key '{}'",
                            line_no, key));
                    }
                } else {
                    if (key == "deps") {
                        auto arr = parse_string_array(val);
                        if (!arr) {
                            return std::unexpected(support::format(
                                "slang.lock:{}: {}", line_no, arr.error()));
                        }
                        current_pkg->deps = std::move(*arr);
                    } else {
                        auto str = parse_quoted(val);
                        if (!str) {
                            return std::unexpected(support::format(
                                "slang.lock:{}: {}", line_no, str.error()));
                        }
                        if (key == "name") current_pkg->name = *str;
                        else if (key == "version") current_pkg->version = *str;
                        else if (key == "root") current_pkg->root = *str;
                    }
                }
            }
        }

        if (nl == std::string_view::npos)
            break;
        pos = nl + 1;
    }

    return lock;
}

std::expected<Lockfile, std::string>
load_lockfile_file(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::unexpected(
            support::format("failed to open '{}'", path.string()));
    }
    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    if (file.bad()) {
        return std::unexpected(
            support::format("failed to read '{}'", path.string()));
    }
    return parse_lockfile(content);
}

} // namespace slang::module
