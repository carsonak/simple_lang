#define _POSIX_C_SOURCE 200809L
#include <unistd.h>

#include <iostream>

#include "slang/driver/driver.hpp"

int main(int argc, char* argv[])
{
    auto opts = slang::driver::parse_cli_args(argc, argv);
    if (!opts) {
        std::cerr << "error: " << opts.error() << '\n';
        slang::driver::print_usage(std::cerr, argc > 0 ? argv[0] : "slangc");
        return 1;
    }

    if (opts->input_files.empty() && isatty(fileno(stdin)) != 0)
        opts->interactive = true;

    slang::driver::Driver driver(*opts);
    return driver.run(std::cin, std::cout, std::cerr, &std::clog);
}
