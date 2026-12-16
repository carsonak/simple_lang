/// @file
/// @brief libFuzzer target: generated programs do the same at `-O0` and `-O3`.

#include <cstdlib>
#include <iostream>

#include "targets.hpp"

/// @brief Makes a program from @p data and checks it.
/// @param data Choices of the generator.
/// @param size Number of bytes.
/// @return 0, as libFuzzer asks.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    slang::fuzz::Choices choices({data, size});
    const std::string source = slang::fuzz::generate_program(choices);
    // In this process, so that the fuzzer sees which code it reaches.
    std::string wrong = slang::fuzz::check_text(source);
    if (wrong.empty())
        wrong = slang::fuzz::check_program(source);
    if (!wrong.empty()) {
        std::cerr << source << '\n' << wrong << '\n';
        std::abort();
    }
    return 0;
}
