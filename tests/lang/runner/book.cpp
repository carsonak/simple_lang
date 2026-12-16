/// @file
/// @brief Checks of the documentation as a book.

#include "book.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <format>
#include <fstream>
#include <map>
#include <ranges>
#include <set>
#include <utility>

#include "lang_test.hpp"
#include "slang/diag/codes.hpp"

namespace slang::lang_test {

namespace fs = std::filesystem;

namespace {

/// What an entry of the table of contents has when it belongs to an error page.
constexpr std::string_view kErrorPages = "](errors/";
/// The entry that the error pages stand below.
constexpr std::string_view kErrorIndex = "](errors/index.md)";

/// @brief A link in a document.
struct Link {
    std::size_t line = 0; ///< Line that it stands in, from 1.
    std::string text;     ///< What the reader sees.
    std::string file;     ///< File it names; empty for the document itself.
    std::string heading;  ///< What follows the `#`; may be empty.
};

/// @brief Calls a function with every line of a document outside of code blocks.
/// @param text Markdown.
/// @param use Receives the number of the line, from 1, and the line.
template <typename Use>
void each_line(std::string_view text, Use use)
{
    bool in_block = false;
    std::size_t number = 0;
    for (const auto part : std::views::split(text, '\n')) {
        const std::string_view line(part);
        ++number;
        if (line.substr(std::min(line.find_first_not_of(' '), line.size()))
                .starts_with("```"))
            in_block = !in_block;
        else if (!in_block)
            use(number, line);
    }
}

/// @brief Finds the links in a document.
/// @param text Markdown.
/// @return Links to files and headings, without those to the web.
std::vector<Link> links_of(std::string_view text)
{
    std::vector<Link> out;
    each_line(text, [&out](std::size_t number, std::string_view line) {
        bool in_code = false;
        std::size_t open = std::string_view::npos;
        for (std::size_t at = 0; at < line.size(); ++at) {
            if (line[at] == '`')
                in_code = !in_code;
            if (line[at] == '[' && !in_code)
                open = at;
            if (in_code || open == std::string_view::npos ||
                !line.substr(at).starts_with("]("))
                continue;
            const std::size_t end = line.find(')', at);
            if (end == std::string_view::npos)
                return;
            const std::string_view target = line.substr(at + 2, end - at - 2);
            const std::size_t hash = std::min(target.find('#'), target.size());
            if (!target.contains("://"))
                out.push_back({
                    .line = number,
                    .text = std::string(line.substr(open + 1, at - open - 1)),
                    .file = std::string(target.substr(0, hash)),
                    .heading = std::string(
                        target.substr(std::min(hash + 1, target.size()))),
                });
            open = std::string_view::npos;
            at = end;
        }
    });
    return out;
}

/// @brief Finds what can stand after `#` in a link to a document.
/// @param text Markdown.
/// @return A name for each heading, made the way that GitHub and mdBook do.
std::set<std::string> headings_of(std::string_view text)
{
    std::set<std::string> out;
    std::map<std::string, int> seen;
    each_line(text, [&](std::size_t, std::string_view line) {
        const std::size_t level = line.find_first_not_of('#');
        if (level == 0 || level == std::string_view::npos || line[level] != ' ')
            return;
        std::string name;
        for (const char c : line.substr(level + 1)) {
            const auto byte = static_cast<unsigned char>(c);
            if (c == ' ')
                name += '-';
            else if (std::isalnum(byte) != 0 || c == '-' || c == '_' || byte >= 0x80)
                name += static_cast<char>(std::tolower(byte));
        }
        const int before = seen[name]++;
        out.insert(before == 0 ? name : std::format("{}-{}", name, before));
    });
    return out;
}

/// @brief Writes the link to the page of a code.
/// @param code The code.
/// @param dir Directory of the page as seen from the document.
/// @param text What the reader sees.
/// @return Markdown.
std::string page_link(const diag::CodeInfo& code, std::string_view dir,
                      std::string_view text)
{
    return std::format("[{}]({}{}.md)", text, dir, code.name);
}

/// @brief Checks the links of a document.
/// @param path The document.
/// @param name What it is called in the report.
/// @param gaps Receives links that lead nowhere.
void check_links(const fs::path& path, const std::string& name,
                 std::set<std::string>& gaps)
{
    const std::string text = read_file(path);
    for (const Link& link : links_of(text)) {
        const fs::path target =
            link.file.empty() ? path : path.parent_path() / link.file;
        if (!fs::exists(target)) {
            gaps.insert(std::format("{}:{}: no file '{}'", name, link.line,
                                    link.file));
        } else if (!link.heading.empty() &&
                   !headings_of(read_file(target)).contains(link.heading)) {
            gaps.insert(std::format("{}:{}: no heading '#{}' in '{}'", name,
                                    link.line, link.heading, link.file));
        }
    }
}

/// @brief Checks the rules that the page of a code names.
/// @param path The page.
/// @param name What it is called in the report.
/// @param gaps Receives rules that the linked document does not state.
void check_rules(const fs::path& path, const std::string& name,
                 std::set<std::string>& gaps)
{
    const std::string text = read_file(path);
    const std::size_t at = text.rfind("\nRule: ");
    if (at == std::string::npos)
        return;
    for (const Link& link : links_of(std::string_view(text).substr(at + 1))) {
        const std::string document = read_file(path.parent_path() / link.file);
        if (!document.contains(std::format("<!-- rule: {} ", link.text)))
            gaps.insert(std::format("{}: '{}' does not state the rule '{}'", name,
                                    link.file, link.text));
    }
}

} // namespace

std::string error_index()
{
    constexpr std::array<std::pair<std::string_view, std::string_view>, 6> kGroups{{
        {"L", "Characters and words"},
        {"P", "Syntax"},
        {"M", "Modules"},
        {"S", "Names, types, and ownership"},
        {"W", "Warnings"},
        {"RT", "Programs that were stopped"},
    }};
    std::string out =
        "# Errors\n\n"
        "Every mistake that the compiler or a running program reports has a code. "
        "`slangc explain S0041` prints its page: what it means, what usually "
        "causes it, and how to fix it. A code keeps its meaning for ever.\n";
    for (const auto& [prefix, title] : kGroups) {
        bool is_empty = true;
        for (const diag::CodeInfo& code : diag::all_codes()) {
            if (code.name.substr(0, code.name.find_first_of("0123456789")) != prefix)
                continue;
            if (std::exchange(is_empty, false))
                out += std::format("\n## {}\n\n| Code | Means |\n| --- | --- |\n",
                                   title);
            out += std::format("| {} | {} |\n", page_link(code, "", code.name),
                               code.title);
        }
    }
    return out;
}

std::string with_error_pages(std::string_view summary)
{
    std::string out;
    while (!summary.empty()) {
        const std::size_t end = std::min(summary.find('\n'), summary.size());
        const std::string_view line = summary.substr(0, end);
        summary.remove_prefix(std::min(end + 1, summary.size()));
        const bool is_index = line.contains(kErrorIndex);
        if (line.contains(kErrorPages) && !is_index)
            continue;
        out.append(line).push_back('\n');
        if (!is_index)
            continue;
        for (const diag::CodeInfo& code : diag::all_codes())
            out += std::format(
                "    - {}\n",
                page_link(code, "errors/",
                          std::format("{}: {}", code.name, code.title)));
    }
    return out;
}

void write_error_lists(const fs::path& root)
{
    const fs::path summary = root / "docs/SUMMARY.md";
    const std::string contents = with_error_pages(read_file(summary));
    std::ofstream(summary, std::ios::binary) << contents;
    std::ofstream(root / "docs/errors/index.md", std::ios::binary) << error_index();
}

bool has_page_form(std::string_view page)
{
    const std::size_t title = std::min(page.find('\n'), page.size());
    const std::size_t cause = page.find("\n## Cause\n");
    const std::size_t fix = page.find("\n## Fix\n");
    const std::size_t rule = page.rfind("\nRule: [");
    const auto has_text = [page](std::size_t from, std::size_t to) {
        return page.substr(from, to - from).find_first_not_of("\n") !=
               std::string_view::npos;
    };
    const bool has_rule = rule != std::string_view::npos && fix < rule;
    return cause < fix && fix != std::string_view::npos &&
           (has_rule || page.contains("\n```slang ignore=")) &&
           has_text(title, cause) && has_text(cause + 10, fix) &&
           has_text(fix + 8, rule);
}

std::vector<std::string> find_book_gaps(const fs::path& root)
{
    std::set<std::string> gaps;
    const fs::path docs = root / "docs";
    const std::string summary = read_file(docs / "SUMMARY.md");
    if (with_error_pages(summary) != summary)
        gaps.insert("docs/SUMMARY.md: its error pages are out of date; run with "
                    "SLANG_BLESS=1");
    if (read_file(docs / "errors/index.md") != error_index())
        gaps.insert("docs/errors/index.md: out of date; run with SLANG_BLESS=1");
    for (const diag::CodeInfo& code : diag::all_codes()) {
        if (!has_page_form(read_file(docs / std::format("errors/{}.md", code.name))))
            gaps.insert(std::format("{}: its page lacks 'Cause', 'Fix', or 'Rule:'",
                                    code.name));
    }

    std::set<fs::path> in_book;
    for (const Link& link : links_of(summary))
        in_book.insert((docs / link.file).lexically_normal());
    std::vector<fs::path> documents{root / "README.md"};
    for (const auto& entry : fs::recursive_directory_iterator(docs)) {
        if (entry.path().extension() == ".md")
            documents.push_back(entry.path().lexically_normal());
    }
    for (const fs::path& path : documents) {
        const std::string name = path.lexically_relative(root).generic_string();
        check_links(path, name, gaps);
        if (path.parent_path().filename() == "errors")
            check_rules(path, name, gaps);
        if (path.filename() != "SUMMARY.md" && path != documents.front() &&
            !in_book.contains(path))
            gaps.insert(name + ": not in docs/SUMMARY.md");
    }
    return {gaps.begin(), gaps.end()};
}

} // namespace slang::lang_test
