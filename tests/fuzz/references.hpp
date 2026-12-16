/// @file
/// @brief Makes programs out of references that the compiler has accepted.

#ifndef SLANG_TESTS_FUZZ_REFERENCES_HPP
#define SLANG_TESTS_FUZZ_REFERENCES_HPP

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <string_view>

#include "generator.hpp"

namespace slang::fuzz {

/// @brief Answers whether the compiler accepts a program.
using Accepts = std::function<bool(const std::string&)>;

/// @brief How often the compiler accepted each entry of the generator's tables.
using Tally = std::map<std::string_view, std::size_t>;

/// @brief Returns a tally with every entry at 0. An entry that stays there is
///        never tried in a valid place, so it is wrong or useless.
[[nodiscard]] Tally empty_tally();

/// @brief Writes a program statement by statement and keeps what is accepted.
///
/// Nothing here knows which references are valid: the statements are chosen at
/// random, and most of those that the compiler refuses are wrong. Those that it
/// accepts must be right, so the result must run without a memory error.
/// @param choices Decides what is tried.
/// @param accepts Asks the compiler; called once per statement.
/// @param tally Counts the entries that end up in the program.
/// @return The source, which @p accepts agreed to.
[[nodiscard]] std::string generate_references(Choices& choices,
                                              const Accepts& accepts,
                                              Tally& tally);

} // namespace slang::fuzz

#endif // SLANG_TESTS_FUZZ_REFERENCES_HPP
