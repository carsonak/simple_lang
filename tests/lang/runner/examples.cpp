/// @file
/// @brief Examples in Markdown and in `///` comments, read as tests, and the messages
///        that error pages quote.

#include "lang_test.hpp"
#include "text.hpp"

#include <algorithm>
#include <filesystem>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace slang::lang_test {

namespace fs = std::filesystem;
using detail::doc_comments;
using detail::lines;
using detail::trim;
using detail::words;

TestList doc_tests(const fs::path& path)
{
    TestList found;
    std::string text = read_file(path);
    if (path.extension() == ".sl")
        text = doc_comments(text);
    LangTest test;
    std::vector<ExampleFile> files; // Of the next example.
    std::string file_name;          // Of the block that is such a file.
    bool in_example = false; // Inside a block of simple_lang.
    bool in_output = false;  // Inside what the last example prints.
    bool in_other = false;   // Inside a block of something else.
    bool takes_output = false;
    bool in_message = false;  // Inside the messages of an error page.
    std::vector<std::string> messages;
    std::size_t number = 0;
    for (const std::string_view line : lines(text)) {
        ++number;
        const std::string_view bare = trim(line);
        if (in_message && !bare.starts_with("```")) {
            if (!bare.empty())
                messages.emplace_back(bare);
            continue;
        }
        if (in_message) {
            in_message = false;
            continue;
        }
        if (bare == "```text message") {
            in_message = true;
            continue;
        }
        if (!bare.starts_with("```")) {
            if (in_example)
                test.source.append(line).push_back('\n');
            else if (in_output)
                found.tests.back().output.append(line).push_back('\n');
            else if (!in_other && !bare.empty())
                takes_output = false;
            continue;
        }
        if (in_example || in_output || in_other) {
            takes_output = in_example && test.kind == Kind::Run;
            if (in_example && !file_name.empty()) {
                files.push_back({.name = std::exchange(file_name, {}),
                                 .source = std::exchange(test, {}).source});
            } else if (in_example) {
                test.files = std::exchange(files, {});
                found.tests.push_back(std::exchange(test, {}));
            }
            in_example = in_output = in_other = false;
            continue;
        }
        const std::string_view info = bare.substr(3);
        if (info.empty())
            found.problems.push_back(std::format(
                "{}:{}: a block without a language; write 'slang', or 'text'",
                path.string(), number));
        const auto marks = words(info);
        in_output = takes_output && info == "text output";
        in_example = !marks.empty() && marks[0] == "slang" &&
                     !info.contains(" ignore=");
        in_other = !in_output && !in_example;
        if (!in_example)
            continue;
        test.path = std::format("{}:{}", path.string(), number);
        const auto value = [&marks](std::string_view key) {
            return std::string_view(marks[1]).substr(key.size());
        };
        if (marks.size() == 1)
            continue;
        if (marks.size() == 2 && marks[1] == "run") {
            test.kind = Kind::Run;
        } else if (marks.size() == 2 && marks[1] == "test") {
            test.is_test_files = true;
        } else if (marks.size() == 2 && marks[1].starts_with("file=")) {
            file_name = value("file=");
        } else if (marks.size() == 2 && marks[1].starts_with("trap=")) {
            test.kind = Kind::Trap;
            test.trap = value("trap=");
        } else if (marks.size() == 2 && marks[1].starts_with("reject=")) {
            test.kind = Kind::Reject;
            for (const auto code : std::views::split(value("reject="), ',')) {
                test.expected.push_back({.file = {},
                                         .line = 0,
                                         .code = std::string(
                                             std::string_view(code))});
                // A warning fails the build only when asked to.
                if (test.expected.back().code.starts_with('W') &&
                    !std::ranges::contains(test.flags, "--deny-warnings"))
                    test.flags.emplace_back("--deny-warnings");
            }
        } else {
            found.problems.push_back(std::format(
                "{}: unknown mark in '{}'; use reject=, trap=, run, test, file=, or ignore=",
                test.path.string(), bare));
        }
    }
    if (!files.empty())
        found.problems.push_back(std::format(
            "{}: no example uses '{}'", path.string(), files.front().name.string()));
    // A failing example of an error page must print one of the page's messages.
    if (!messages.empty())
        for (LangTest& example : found.tests)
            if (example.kind == Kind::Reject || example.kind == Kind::Trap) {
                example.messages = messages;
                example.message_code = path.stem().string();
            }
    return found;
}

bool message_matches(std::string_view pattern, std::string_view message)
{
    // Split the pattern at its holes; the literal parts must appear in order,
    // the first at the start, the last at the end, each hole taking at least
    // one character. Earliest matches leave the most room to what follows.
    std::vector<std::string_view> parts;
    std::size_t from = 0;
    while (true) {
        const std::size_t open = pattern.find('{', from);
        const std::size_t close =
            open == std::string_view::npos ? open : pattern.find('}', open);
        if (close == std::string_view::npos) {
            parts.push_back(pattern.substr(from));
            break;
        }
        parts.push_back(pattern.substr(from, open - from));
        from = close + 1;
    }
    if (parts.size() == 1)
        return pattern == message;
    if (!message.starts_with(parts.front()) || !message.ends_with(parts.back()) ||
        message.size() < parts.front().size() + parts.back().size() + parts.size() - 1)
        return false;
    std::size_t at = parts.front().size();
    const std::size_t end = message.size() - parts.back().size();
    for (std::size_t i = 1; i + 1 < parts.size(); ++i) {
        const std::size_t found = message.substr(0, end).find(parts[i], at + 1);
        if (found == std::string_view::npos)
            return false;
        at = found + parts[i].size();
    }
    return at < end;
}

TestList find_examples(const fs::path& root)
{
    TestList found;
    const auto add = [&found](const fs::path& path) {
        if (path.extension() != ".md" && path.extension() != ".sl")
            return;
        TestList examples = doc_tests(path);
        std::ranges::move(examples.tests, std::back_inserter(found.tests));
        std::ranges::move(examples.problems, std::back_inserter(found.problems));
    };
    if (!fs::is_directory(root)) {
        add(root);
        return found;
    }
    for (const auto& file : fs::recursive_directory_iterator(root))
        add(file.path());
    std::ranges::sort(found.tests, {}, &LangTest::path);
    std::ranges::sort(found.problems);
    return found;
}

} // namespace slang::lang_test
