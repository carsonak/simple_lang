/// @file
/// @brief Thin CLI entry point for the `slangc` compiler executable.

#include <iostream>

#include "slang/driver/driver.hpp"

/// @brief Parses CLI arguments and delegates execution to slang::driver::Driver.
/// @param argc Number of command-line arguments.
/// @param argv Array of command-line argument strings.
/// @return Exit status of the command, or `1` when the command line is wrong.
int main(int argc, char* argv[])
{
    const auto opts = slang::driver::parse_cli_args(argc, argv);
    if (!opts) {
        std::cerr << "error: " << opts.error()
                  << "\n'slangc help' lists the commands and options\n";
        return 1;
    }
    slang::driver::Driver driver(*opts);
    return driver.run(std::cin, std::cout, std::cerr, &std::clog);
}
