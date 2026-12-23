/// @file
/// @brief The number that everything random in the tests starts from.

#ifndef SLANG_TESTS_SUPPORT_TEST_KEY_HPP
#define SLANG_TESTS_SUPPORT_TEST_KEY_HPP

#include <cstdint>
#include <cstdlib>

namespace slang::test_support {

/// @brief Reads `SLANG_TEST_KEY`.
///
/// scripts/verify.sh gives each run another key and prints it. So every run tries inputs that none
/// has tried, and the key brings them back. Random numbers of a test have to start from it, and
/// from nothing else.
/// @return The key; 0 without one, so that tests started by hand do the same each time.
inline std::uint32_t test_key() {
  const char* const text = std::getenv("SLANG_TEST_KEY");
  return text == nullptr ? 0 : static_cast<std::uint32_t>(std::strtoul(text, nullptr, 10));
}

} // namespace slang::test_support

#endif // SLANG_TESTS_SUPPORT_TEST_KEY_HPP
