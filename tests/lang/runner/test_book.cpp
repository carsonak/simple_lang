/// @file
/// @brief The documentation is complete, and its links lead somewhere.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "book.hpp"
#include "../../support/temp_dir.hpp"
#include "slang/diag/codes.hpp"

using namespace slang::lang_test;
namespace fs = std::filesystem;

namespace {

/// A page as it should be.
constexpr std::string_view kPage = "# S0030: unknown field or method\n"
                                   "\n"
                                   "The type has none of this name.\n"
                                   "\n"
                                   "## Cause\n"
                                   "\n"
                                   "Mostly a misspelt name.\n"
                                   "\n"
                                   "## Fix\n"
                                   "\n"
                                   "Write the name as the type does.\n"
                                   "\n"
                                   "Rule: [a.b](../spec.md#names--types)\n";

/// @brief A small book in a directory that goes away with the test.
class Book {
public:
    Book() : root_(slang::test_support::unique_temp_dir("slang_book_test"))
    {
        fs::remove_all(root_);
        write("README.md", "[Names](docs/spec.md#names--types)\n");
        write("docs/spec.md", "# Spec\n\n## Names & Types\n\n"
                              "A rule. <!-- rule: a.b accept-only -->\n");
        write("docs/SUMMARY.md",
              "# Summary\n\n- [Spec](spec.md)\n- [Errors](errors/index.md)\n"
              "- [End](spec.md)\n");
        for (const auto& code : slang::diag::all_codes())
            write(std::format("docs/errors/{}.md", code.name), kPage);
        write_error_lists(root_);
    }
    Book(const Book&) = delete;
    Book& operator=(const Book&) = delete;
    ~Book() { fs::remove_all(root_); }

    /// @brief Writes a file of the book.
    /// @param name Its path.
    /// @param text Its content.
    void write(const fs::path& name, std::string_view text) const
    {
        fs::create_directories((root_ / name).parent_path());
        std::ofstream(root_ / name, std::ios::binary) << text;
    }

    /// @brief Looks for mistakes.
    /// @return As find_book_gaps() does.
    [[nodiscard]] std::vector<std::string> gaps() const
    {
        return find_book_gaps(root_);
    }

private:
    fs::path root_;
};

} // namespace

TEST_CASE("The table of contents and the list of errors name every code", "[lang]")
{
    const std::string before = "- [Errors](errors/index.md)\n"
                               "    - [S9999: gone](errors/S9999.md)\n"
                               "- [Next](next.md)\n";
    const std::string after = with_error_pages(before);
    CHECK_FALSE(after.contains("S9999"));
    CHECK(after.contains("    - [S0030: unknown field or method](errors/S0030.md)\n"));
    CHECK(after.ends_with("- [Next](next.md)\n"));
    CHECK(with_error_pages(after) == after);

    const std::string index = error_index();
    CHECK(index.contains("\n## Syntax\n"));
    CHECK(index.contains("| [RT0010](RT0010.md) | index out of range |\n"));
}

TEST_CASE("An error page says what, why, and what to do", "[lang]")
{
    CHECK(has_page_form(kPage));
    for (const std::string_view part :
         {"The type has none of this name.\n", "## Cause\n",
          "Mostly a misspelt name.\n", "## Fix\n",
          "Write the name as the type does.\n",
          "Rule: [a.b](../spec.md#names--types)\n"}) {
        std::string page(kPage);
        page.erase(page.find(part), part.size());
        INFO(page);
        CHECK_FALSE(has_page_form(page));
    }

    CHECK(has_page_form("# RT1: a\n\nB.\n\n## Cause\n\nC.\n\n"
                        "```slang ignore=not yet\n```\n\n## Fix\n\nD.\n"));
}

TEST_CASE("Mistakes in the book are found", "[lang]")
{
    using Lines = std::vector<std::string>;
    const Book book;
    REQUIRE(book.gaps().empty());

    SECTION("a page that the table of contents does not name")
    {
        book.write("docs/guide/a.md", "# A\n");
        CHECK(book.gaps() == Lines{"docs/guide/a.md: not in docs/SUMMARY.md"});
    }
    SECTION("links to nowhere, but not in code")
    {
        book.write("docs/spec.md",
                   "# Names & Types\n[a](b.md) `[a](c.md)` [a](#names--types)\n"
                   "```text\n[a](d.md)\n```\n[a](#Names) [web](https://x.org/y)\n"
                   "<!-- rule: a.b -->\n");
        CHECK(book.gaps() == Lines{"docs/spec.md:2: no file 'b.md'",
                                   "docs/spec.md:6: no heading '#Names' in ''"});
    }
    SECTION("lists that are out of date")
    {
        book.write("docs/errors/index.md", "# Errors\n");
        CHECK(book.gaps() ==
              Lines{"docs/errors/index.md: out of date; run with SLANG_BLESS=1"});
    }
    SECTION("a page without its parts")
    {
        book.write("docs/errors/S0030.md", "# S0030: unknown field or method\n");
        CHECK(book.gaps() ==
              Lines{"S0030: its page lacks 'Cause', 'Fix', or 'Rule:'"});
    }
    SECTION("a rule that nothing states")
    {
        std::string page(kPage);
        page.replace(page.find("[a.b]"), 5, "[a.c]");
        book.write("docs/errors/S0030.md", page);
        CHECK(book.gaps() == Lines{"docs/errors/S0030.md: '../spec.md' does not "
                                   "state the rule 'a.c'"});
    }
}
