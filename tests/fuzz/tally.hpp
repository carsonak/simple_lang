/// @file
/// @brief Counts how often something came up, to see what is never tried.

#ifndef SLANG_TESTS_FUZZ_TALLY_HPP
#define SLANG_TESTS_FUZZ_TALLY_HPP

#include <cstddef>
#include <map>
#include <string_view>

namespace slang::fuzz {

/// @brief How often each entry of a table was used.
using Tally = std::map<std::string_view, std::size_t>;

} // namespace slang::fuzz

#endif // SLANG_TESTS_FUZZ_TALLY_HPP
