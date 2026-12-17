/// @file
/// @brief Breaks one rule of the language somewhere in a valid program.

#ifndef SLANG_TESTS_FUZZ_MISTAKES_HPP
#define SLANG_TESTS_FUZZ_MISTAKES_HPP

#include <cstddef>
#include <string>
#include <string_view>

#include "generator.hpp"
#include "tally.hpp"

namespace slang::fuzz {

/// @brief A program with one mistake, and the same program without it.
struct Mistake {
    std::string wrong;        ///< Must be rejected.
    std::string right;        ///< Must be accepted.
    std::string_view code;    ///< What the error must be, such as `S0042`.
    std::size_t line = 0;     ///< Where it must be. The only line with an error.
};

/// @brief Returns a tally with every mistake, and every construct that they are
///        put into, at 0.
[[nodiscard]] Tally empty_mistake_tally();

/// @brief Writes a valid program and puts a mistake into it.
///
/// The mistake lies at any statement, inside up to four constructs, such as a
/// closure in a loop of a generic function. A rule must hold in all of them.
/// @param choices Decides everything.
/// @param tally Counts what was used.
/// @return The program with the mistake, and without it.
[[nodiscard]] Mistake make_mistake(Choices& choices, Tally& tally);

} // namespace slang::fuzz

#endif // SLANG_TESTS_FUZZ_MISTAKES_HPP
