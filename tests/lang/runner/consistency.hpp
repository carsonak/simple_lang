/// @file
/// @brief Compares the codes, the specification, the error pages, and the tests.

#ifndef SLANG_TESTS_LANG_CONSISTENCY_HPP
#define SLANG_TESTS_LANG_CONSISTENCY_HPP

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace slang::lang_test {

/// @brief What a repository says about its codes and rules.
struct Inventory {
  std::set<std::string> listed;    ///< Codes in `codes.def`.
  std::set<std::string> emitted;   ///< Codes in the sources of compiler, runtime, and std.
  std::set<std::string> tested;    ///< Codes named in tests.
  std::set<std::string> explained; ///< Codes with a page that has a failing and a working example.
  std::map<std::string, bool> rules; ///< Rules in `docs/`, and whether they can be broken.
  std::set<std::string> accepted;    ///< Rules with an accepted program.
  std::set<std::string> rejected;    ///< Rules with a rejected or trapping one.
};

/// @brief Reads the inventory of a source tree.
/// @param root Directory with `lib`, `std`, `docs`, and `tests`.
/// @return What was found.
[[nodiscard]] Inventory take_inventory(const std::filesystem::path& root);

/// @brief Compares the parts of an inventory.
/// @param inventory What to compare.
/// @return One entry per gap, such as `S0041: no page in docs/errors`, sorted.
[[nodiscard]] std::vector<std::string> find_gaps(const Inventory& inventory);

/// @brief Compares gaps with the ones that are known.
/// @param gaps Result of find_gaps().
/// @param known Lines of `known_gaps.txt`; a `#` starts a comment.
/// @return Gaps that are not known, and known ones that are gone.
[[nodiscard]] std::vector<std::string> compare_gaps(const std::vector<std::string>& gaps,
                                                    std::string_view known);

} // namespace slang::lang_test

#endif // SLANG_TESTS_LANG_CONSISTENCY_HPP
