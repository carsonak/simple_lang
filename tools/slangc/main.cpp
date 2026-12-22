/// @file
/// @brief Thin CLI entry point for the `slangc` compiler executable.

#include <iostream>

#include "slang/driver/driver.hpp"
#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_process.h"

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
    const int status = driver.run(std::cin, std::cout, std::cerr, &std::clog);
    // `slangc run` runs the program in this process. Returning would destroy what its
    // coroutines that did not stop may still use.
    if (slang_rt_tasks_finish() == 0) {
        std::cout.flush();
        slang_rt_process_exit(status);
    }
    return status;
}
