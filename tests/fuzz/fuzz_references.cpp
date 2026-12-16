/// @file
/// @brief libFuzzer target: programs about references that the compiler accepts
///        never use memory that is gone.

#include <cstdlib>
#include <iostream>

#include "references.hpp"
#include "targets.hpp"

/// @brief Makes a program from @p data and checks it.
/// @param data Choices of the generator.
/// @param size Number of bytes.
/// @return 0, as libFuzzer asks.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    static slang::fuzz::Tally tally;
    slang::fuzz::Choices choices({data, size});
    const std::string source = slang::fuzz::generate_references(
        choices, slang::fuzz::is_accepted, tally);
    std::string wrong = slang::fuzz::check_text(source);
    if (wrong.empty())
        wrong = slang::fuzz::check_references(source);
    if (!wrong.empty()) {
        std::cerr << source << '\n' << wrong << '\n';
        std::abort();
    }
    return 0;
}
