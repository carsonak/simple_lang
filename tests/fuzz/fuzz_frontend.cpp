/// @file
/// @brief libFuzzer target: no text makes the compiler crash, hang, or produce
///        wrong IR. Its inputs are programs whose tokens are changed.

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <random>

#include "targets.hpp"

extern "C" std::size_t LLVMFuzzerMutate(std::uint8_t* data, std::size_t size,
                                        std::size_t max_size);

namespace {

/// @brief Changes tokens of one input, with new ones from another.
/// @param text Input to change.
/// @param other Input to take tokens from.
/// @param out Receives the result.
/// @param max_size Space in @p out.
/// @param seed Decides what changes.
/// @return Size of the result.
std::size_t change(std::string_view text, std::string_view other,
                   std::uint8_t* out, std::size_t max_size, unsigned seed)
{
    std::minstd_rand random(seed);
    std::array<std::uint8_t, 64> bytes{};
    for (std::uint8_t& byte : bytes)
        byte = static_cast<std::uint8_t>(random() >> 8U & 0xFFU);
    slang::fuzz::Choices choices(bytes);
    const std::string changed =
        slang::fuzz::change_tokens(text, other, choices);
    const std::size_t size = std::min(changed.size(), max_size);
    std::memcpy(out, changed.data(), size);
    return size;
}

/// @brief Views the bytes of an input as text.
std::string_view as_text(const std::uint8_t* data, std::size_t size)
{
    return {reinterpret_cast<const char*>(data), size};
}

} // namespace

/// @cond
extern "C" std::size_t LLVMFuzzerCustomMutator(std::uint8_t* data,
                                               std::size_t size,
                                               std::size_t max_size,
                                               unsigned seed)
{
    if (seed % 16 == 0)
        return LLVMFuzzerMutate(data, size, max_size);
    const std::string text(as_text(data, size));
    return change(text, text, data, max_size, seed);
}

extern "C" std::size_t
LLVMFuzzerCustomCrossOver(const std::uint8_t* data1, std::size_t size1,
                          const std::uint8_t* data2, std::size_t size2,
                          std::uint8_t* out, std::size_t max_out, unsigned seed)
{
    return change(as_text(data1, size1), as_text(data2, size2), out, max_out, seed);
}
/// @endcond

/// @brief Compiles @p data.
/// @param data Text of a program.
/// @param size Number of bytes.
/// @return 0, as libFuzzer asks.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if (const std::string wrong =
            slang::fuzz::check_text(std::string(as_text(data, size)));
        !wrong.empty()) {
        std::cerr << wrong << '\n';
        std::abort();
    }
    return 0;
}
