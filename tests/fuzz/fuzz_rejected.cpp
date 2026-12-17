/// @file
/// @brief libFuzzer target: a program with one mistake is rejected for it.

#include <cstdlib>
#include <iostream>

#include "mistakes.hpp"
#include "targets.hpp"

/// @brief Makes a program from @p data, puts a mistake into it, and checks that
///        the compiler finds it.
/// @param data Choices of the generator.
/// @param size Number of bytes.
/// @return 0, as libFuzzer asks.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    static slang::fuzz::Tally tally;
    slang::fuzz::Choices choices({data, size});
    const auto mistake = slang::fuzz::make_mistake(choices, tally);
    const std::string wrong = slang::fuzz::check_rejected(mistake);
    if (!wrong.empty()) {
        std::cerr << mistake.wrong << '\n' << wrong << '\n';
        std::abort();
    }
    return 0;
}
