/// @file
/// @brief Thin CLI entry point for the `slangc` compiler executable.

/// @cond
#define _POSIX_C_SOURCE 200809L
/// @endcond
#include <unistd.h>

#include <iostream>

#include "slang/driver/driver.hpp"

/// @brief Parses CLI arguments and delegates execution to slang::driver::Driver.
/// @param argc Number of command-line arguments.
/// @param argv Array of command-line argument strings.
/// @return Exit code (`0` on success, non-zero on CLI or compilation error).
int main(int argc, char* argv[])
{
    auto opts = slang::driver::parse_cli_args(argc, argv);
    if (!opts) {
        std::cerr << "error: " << opts.error() << '\n';
        slang::driver::print_usage(std::cerr, argc > 0 ? argv[0] : "slangc");
        return 1;
    }

    if (opts->input_files.empty() && !opts->show_help &&
        isatty(fileno(stdin)) != 0) {
        if (opts->dump_tokens_explicit)
            opts->interactive = true;
        else
            opts->run_repl = true;
    }

    slang::driver::Driver driver(*opts);
    return driver.run(std::cin, std::cout, std::cerr, &std::clog);
}
