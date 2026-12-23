/// @file
/// @brief The codes, the specification, the error pages, and the tests agree.

#include "book.hpp"
#include "consistency.hpp"
#include "lang_test.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

using namespace slang::lang_test;

TEST_CASE("Every code and rule has its tests and its page, and the book is whole", "[lang]") {
  const std::filesystem::path root = SLANG_TEST_SOURCE_DIR;
  if (std::getenv("SLANG_BLESS") != nullptr)
    write_error_lists(root);
  std::vector<std::string> gaps = find_gaps(take_inventory(root));
  std::ranges::move(find_book_gaps(root), std::back_inserter(gaps));
  const auto wrong = compare_gaps(gaps, read_file(root / "tests/lang/known_gaps.txt"));
  std::string report;
  for (const std::string& line : wrong)
    report += "\n" + line;
  INFO(report);
  CHECK(wrong.empty());
}

TEST_CASE("Gaps between codes, rules, pages, and tests are found", "[lang]") {
  using Lines = std::vector<std::string>;
  const Inventory complete{
      .listed = {"S0001"},
      .emitted = {"S0001"},
      .tested = {"S0001"},
      .explained = {"S0001"},
      .rules = {{"a", true}, {"b", false}},
      .accepted = {"a", "b"},
      .rejected = {"a"},
  };
  CHECK(find_gaps(complete).empty());

  Inventory codes = complete;
  codes.listed = {"S0002"};
  codes.emitted = {"S0003"};
  CHECK(find_gaps(codes) == Lines{"S0002: no page in docs/errors with its title, its messages, "
                                  "a failing example, and a working one",
                                  "S0002: no test", "S0002: nothing reports it",
                                  "S0003: not in codes.def"});

  Inventory rules = complete;
  rules.accepted = {"c"};
  rules.rejected = {"b"};
  CHECK(find_gaps(rules) == Lines{"a: no accepted program", "a: no rejected program",
                                  "b: marked accept-only, but a program breaks it",
                                  "b: no accepted program",
                                  "c: tested, but no document states it"});

  CHECK(compare_gaps({"a: x", "b: y"}, "# why\na: x  # later\nb: y\n").empty());
  CHECK(compare_gaps({"a: x"}, "b: y\n") == Lines{"a: x", "no longer a gap, remove it: b: y"});
}
