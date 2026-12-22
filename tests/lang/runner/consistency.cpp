/// @file
/// @brief Compares the codes, the specification, the error pages, and the tests.

#include "consistency.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <format>
#include <iterator>
#include <ranges>

#include "lang_test.hpp"
#include "slang/diag/codes.hpp"

namespace slang::lang_test {

namespace fs = std::filesystem;

namespace {

/// @brief Collects everything in a text that is written like a code.
/// @param text Text to search.
/// @param out Receives the codes, e.g. `S0041`.
void collect_codes(std::string_view text, std::set<std::string>& out)
{
    const auto is_word = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    const auto is_digit = [](char c) { return c >= '0' && c <= '9'; };
    for (std::size_t at = 0; at < text.size();) {
        if (!is_word(text[at])) {
            ++at;
            continue;
        }
        std::size_t end = at;
        while (end < text.size() && is_word(text[end]))
            ++end;
        const std::string_view word = text.substr(at, end - at);
        const std::size_t letters = word.starts_with("RT") ? 2 : 1;
        if (word.size() == letters + 4 &&
            std::string_view("LPMSWR").contains(word[0]) &&
            std::ranges::all_of(word.substr(letters), is_digit))
            out.emplace(word);
        at = end;
    }
}

/// @brief Calls a function with every file of a directory.
/// @param dir Directory, searched with all below it. It may be missing.
/// @param endings File endings to look at.
/// @param use Receives the path and the content.
template <typename Use>
void each_file(const fs::path& dir, std::initializer_list<std::string_view> endings,
               Use use)
{
    if (!fs::exists(dir))
        return;
    for (const auto& entry : fs::recursive_directory_iterator(dir)) {
        const std::string ending = entry.path().extension().string();
        if (entry.is_regular_file() &&
            std::ranges::find(endings, ending) != endings.end())
            use(entry.path(), read_file(entry.path()));
    }
}

/// @brief Reads the rules that a document states.
/// @param text Markdown with `<!-- rule: borrow.outlive -->`.
/// @param out Receives the rules and whether they can be broken.
void collect_rules(std::string_view text, std::map<std::string, bool>& out)
{
    constexpr std::string_view kStart = "<!-- rule: ";
    for (std::size_t at = text.find(kStart); at != std::string_view::npos;
         at = text.find(kStart, at)) {
        at += kStart.size();
        const std::string_view rule = text.substr(at, text.find(" -->", at) - at);
        const std::size_t space = rule.find(' ');
        out[std::string(rule.substr(0, space))] =
            space == std::string_view::npos ||
            rule.substr(space + 1) != "accept-only";
    }
}

} // namespace

Inventory take_inventory(const fs::path& root)
{
    Inventory found;
    for (const diag::CodeInfo& code : diag::all_codes())
        found.listed.emplace(code.name);
    const auto collect_emitted = [&found](const fs::path&,
                                          const std::string& text) {
        collect_codes(text, found.emitted);
    };
    each_file(root / "lib", {".cpp", ".hpp"}, collect_emitted);
    each_file(root / "std", {".sl"}, collect_emitted);
    each_file(root / "tests", {".cpp", ".sl"},
              [&found](const fs::path& path, const std::string& text) {
                  // The tests of the runner use codes as mere examples.
                  if (path.parent_path().filename() != "runner")
                      collect_codes(text, found.tested);
              });
    each_file(root / "docs", {".md"},
              [&found](const fs::path&, const std::string& text) {
                  collect_rules(text, found.rules);
              });

    for (const std::string& code : found.listed) {
        const fs::path page = root / "docs/errors" / (code + ".md");
        if (!fs::exists(page))
            continue;
        const std::string text = read_file(page);
        const auto info = diag::info(*diag::find_code(code));
        const TestList examples = doc_tests(page);
        const bool fails =
            text.contains(" ignore=") ||
            text.contains(std::format("@[traps(\"{}\")]", code)) ||
            std::ranges::any_of(examples.tests, [&code](const LangTest& test) {
                return test.trap == code ||
                       std::ranges::find(test.expected, code, &Finding::code) !=
                           test.expected.end();
            });
        const bool works =
            text.contains(" ignore=") ||
            std::ranges::any_of(examples.tests, [](const LangTest& test) {
                return test.kind == Kind::Ok || test.kind == Kind::Run;
            });
        const bool quotes = text.contains("\n## Message\n") &&
                            text.contains("```text message\n");
        if (fails && works && quotes &&
            text.starts_with(std::format("# {}: {}\n", code, info.title)))
            found.explained.insert(code);
    }

    for (const LangTest& test : find_tests(root / "tests/lang").tests) {
        const bool is_accepted = test.kind != Kind::Reject && test.kind != Kind::Trap;
        auto& rules = is_accepted ? found.accepted : found.rejected;
        rules.insert(test.rules.begin(), test.rules.end());
    }
    return found;
}

std::vector<std::string> find_gaps(const Inventory& inventory)
{
    std::set<std::string> gaps;
    for (const std::string& code : inventory.emitted) {
        if (!inventory.listed.contains(code))
            gaps.insert(code + ": not in codes.def");
    }
    for (const std::string& code : inventory.listed) {
        if (!inventory.emitted.contains(code))
            gaps.insert(code + ": nothing reports it");
        if (!inventory.tested.contains(code))
            gaps.insert(code + ": no test");
        if (!inventory.explained.contains(code))
            gaps.insert(code + ": no page in docs/errors with its title, its "
                               "messages, a failing example, and a working one");
    }
    for (const auto& [rule, can_be_broken] : inventory.rules) {
        if (!inventory.accepted.contains(rule))
            gaps.insert(rule + ": no accepted program");
        if (can_be_broken && !inventory.rejected.contains(rule))
            gaps.insert(rule + ": no rejected program");
        if (!can_be_broken && inventory.rejected.contains(rule))
            gaps.insert(rule + ": marked accept-only, but a program breaks it");
    }
    for (const auto* tested : {&inventory.accepted, &inventory.rejected}) {
        for (const std::string& rule : *tested) {
            if (!inventory.rules.contains(rule))
                gaps.insert(rule + ": tested, but no document states it");
        }
    }
    return {gaps.begin(), gaps.end()};
}

std::vector<std::string> compare_gaps(const std::vector<std::string>& gaps,
                                      std::string_view known)
{
    std::set<std::string> expected;
    for (const auto part : std::views::split(known, '\n')) {
        std::string_view line(part);
        line = line.substr(0, line.find('#'));
        const std::size_t last = line.find_last_not_of(" \t\r");
        if (last != std::string_view::npos)
            expected.emplace(line.substr(0, last + 1));
    }
    std::vector<std::string> out;
    for (const std::string& gap : gaps) {
        if (expected.erase(gap) == 0)
            out.push_back(gap);
    }
    for (const std::string& gap : expected)
        out.push_back(std::format("no longer a gap, remove it: {}", gap));
    return out;
}

} // namespace slang::lang_test
