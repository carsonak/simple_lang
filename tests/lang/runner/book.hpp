/// @file
/// @brief `docs/` as a book: its table of contents, the list of errors, the form of their pages,
///        and its links.

#ifndef SLANG_TESTS_LANG_BOOK_HPP
#define SLANG_TESTS_LANG_BOOK_HPP

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slang::lang_test {

/// @brief Writes the list of all codes, by group.
/// @return Markdown for `docs/errors/index.md`.
[[nodiscard]] std::string error_index();

/// @brief Puts an entry for every code below that of the list of errors.
/// @param summary Table of contents, `docs/SUMMARY.md`.
/// @return The table with these entries, replacing the ones it had.
[[nodiscard]] std::string with_error_pages(std::string_view summary);

/// @brief Writes the list of errors and their entries in the table of contents.
/// @param root Directory with `docs`.
void write_error_lists(const std::filesystem::path& root);

/// @brief Checks the form of the page of a code.
///
/// After the title it says what the code means, then under "Cause" what usually leads to it with a
/// wrong example, under "Fix" what to do with a right one, and at the end which rules it belongs
/// to. The rules may be missing while no program can show the code, which an example marked
/// `ignore=` says.
/// @param page Markdown of the page.
/// @return Whether it has this form.
[[nodiscard]] bool has_page_form(std::string_view page);

/// @brief Looks for mistakes in the book.
/// @param root Directory with `docs` and `README.md`.
/// @return One entry per gap, such as `docs/a.md: not in docs/SUMMARY.md`, or `docs/a.md:3: no file
///         'b.md'`, sorted.
[[nodiscard]] std::vector<std::string> find_book_gaps(const std::filesystem::path& root);

} // namespace slang::lang_test

#endif // SLANG_TESTS_LANG_BOOK_HPP
