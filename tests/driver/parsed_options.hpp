/// @file
/// @brief Parses command lines, for tests.
#ifndef SLANG_TESTS_DRIVER_PARSED_OPTIONS_HPP
#define SLANG_TESTS_DRIVER_PARSED_OPTIONS_HPP

#include "slang/driver/driver.hpp"

#include <expected>
#include <string>
#include <vector>

namespace slang::driver_tests {

using driver::DriverOptions;
using driver::parse_cli_args;

/// @brief Parses a command line.
/// @param args Arguments after the program name.
/// @return The options, or the error.
inline std::expected<DriverOptions, std::string> parse(std::vector<const char*> args) {
  args.insert(args.begin(), "slangc");
  return parse_cli_args(static_cast<int>(args.size()), args.data());
}

} // namespace slang::driver_tests

#endif // SLANG_TESTS_DRIVER_PARSED_OPTIONS_HPP
