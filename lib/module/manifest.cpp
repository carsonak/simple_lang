/// @file
/// @brief Implementation of slang::module `slang.toml` manifest parser.

#include "slang/module/manifest.hpp"

#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

#include <cctype>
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

/// @brief Reads one `key = value` of `[build]` or a `[profile.<name>]`.
/// @param key The key.
/// @param val The value as written.
/// @param in_profile Whether the table is a profile, which may say `inherits`.
/// @param out Receives the setting.
/// @return Nothing, or what is wrong, without the line number.
std::expected<void, std::string> parse_build_setting(std::string_view key, std::string_view val,
                                                     bool in_profile, BuildSettings& out)
{
    const auto text = [&]() { return parse_quoted(val); };
    const auto flag = [&]() -> std::expected<bool, std::string> {
        if (val == "true")
            return true;
        if (val == "false")
            return false;
        return std::unexpected(support::format("'{}' is true or false, not {}", key, val));
    };
    if (key == "target-cpu") {
        auto v = text();
        if (!v)
            return std::unexpected(v.error());
        out.target_cpu = *v;
    } else if (key == "opt-level") {
        if (val.size() != 1 || val[0] < '0' || val[0] > '3')
            return std::unexpected(support::format("'opt-level' is 0, 1, 2 or 3, not {}", val));
        out.opt_level = val[0] - '0';
    } else if (key == "trace") {
        auto v = text();
        if (!v)
            return std::unexpected(v.error());
        if (*v != "none" && *v != "names" && *v != "lines")
            return std::unexpected(support::format(
                "'trace' is \"none\", \"names\" or \"lines\", not \"{}\"", *v));
        out.trace = *v;
    } else if (key == "overflow-checks" || key == "frame-pointers") {
        auto v = flag();
        if (!v)
            return std::unexpected(v.error());
        (key == "overflow-checks" ? out.overflow_checks : out.frame_pointers) = *v;
    } else if (key == "inherits" && in_profile) {
        auto v = text();
        if (!v)
            return std::unexpected(v.error());
        out.inherits = *v;
    } else {
        support::Closest near(key);
        for (const std::string_view known :
             {"target-cpu", "opt-level", "trace", "overflow-checks", "frame-pointers"})
            near.offer(known);
        if (in_profile)
            near.offer("inherits");
        const std::string hint = near.hint();
        return std::unexpected(support::format("no setting '{}'{}{}", key,
                                               hint.empty() ? "" : "; ", hint));
    }
    return {};
}

} // namespace

std::expected<Manifest, std::string> parse_manifest(std::string_view content)
{
    Manifest manifest;
    std::string section;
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
            if (line.front() == '[' && line.back() == ']') {
                section = std::string(trim(line.substr(1, line.size() - 2)));
            } else {
                const std::size_t eq = line.find('=');
                if (eq == std::string_view::npos) {
                    return std::unexpected(support::format(
                        "slang.toml:{}: expected 'key = value'", line_no));
                }
                const std::string_view key = trim(line.substr(0, eq));
                const std::string_view val = trim(line.substr(eq + 1));

                if (section == "package") {
                    auto str = parse_quoted(val);
                    if (!str) {
                        return std::unexpected(support::format(
                            "slang.toml:{}: {}", line_no, str.error()));
                    }
                    if (key == "name") manifest.package_name = *str;
                    else if (key == "edition") manifest.edition = *str;
                    else if (key == "entry") manifest.entry = *str;
                } else if (section == "paths" && key == "roots") {
                    auto arr = parse_string_array(val);
                    if (!arr) {
                        return std::unexpected(support::format(
                            "slang.toml:{}: {}", line_no, arr.error()));
                    }
                    manifest.search_paths = std::move(*arr);
                } else if (section == "cache") {
                    auto str = parse_quoted(val);
                    if (!str) {
                        return std::unexpected(support::format(
                            "slang.toml:{}: {}", line_no, str.error()));
                    }
                    if (key == "dir") manifest.cache_dir = *str;
                    else if (key == "limit") manifest.cache_limit = *str;
                    else
                        return std::unexpected(support::format(
                            "slang.toml:{}: [cache] has 'dir' and 'limit', not '{}'",
                            line_no, key));
                } else if (section == "build" || section.starts_with("profile.")) {
                    const bool in_profile = section != "build";
                    BuildSettings& into =
                        in_profile ? manifest.profiles[section.substr(8)] : manifest.build;
                    if (auto ok = parse_build_setting(key, val, in_profile, into); !ok)
                        return std::unexpected(support::format(
                            "slang.toml:{}: [{}]: {}", line_no, section, ok.error()));
                } else if (section == "dependencies") {
                    auto str = parse_quoted(val);
                    if (!str) {
                        return std::unexpected(support::format(
                            "slang.toml:{}: {}", line_no, str.error()));
                    }
                    manifest.deps[std::string(key)] = *str;
                }
            }
        }

        if (nl == std::string_view::npos)
            break;
        pos = nl + 1;
    }

    if (manifest.package_name.empty()) {
        return std::unexpected(
            std::string("slang.toml: missing required [package] name"));
    }
    return manifest;
}

std::expected<Manifest, std::string>
load_manifest_file(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::unexpected(
            support::format("failed to open manifest '{}'", path.string()));
    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    if (file.bad())
        return std::unexpected(
            support::format("failed to read manifest '{}'", path.string()));
    return parse_manifest(content);
}

} // namespace slang::module
