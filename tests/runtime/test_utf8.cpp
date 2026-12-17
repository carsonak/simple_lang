/// @file
/// @brief The UTF-8 check of the runtime against a simple reference, on every
///        input of up to three bytes and on all kinds of longer ones.

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "slang/runtime/runtime_abi.h"

namespace {

using Bytes = std::span<const std::uint8_t>;

/// @brief Writes a number as UTF-8 would, without asking whether it may.
/// @param value Number below 2^21.
/// @param out Receives the bytes.
/// @return How many bytes it takes.
std::size_t encode(std::uint32_t value, std::array<std::uint8_t, 4>& out)
{
    const std::size_t size =
        value < 0x80 ? 1 : value < 0x800 ? 2 : value < 0x10000 ? 3 : 4;
    constexpr std::array<std::uint32_t, 5> kLead{0, 0, 0xC0, 0xE0, 0xF0};
    for (std::size_t i = size; i-- > 1; value >>= 6U)
        out[i] = static_cast<std::uint8_t>(0x80U | (value & 0x3FU));
    out[0] = static_cast<std::uint8_t>(kLead[size] | value);
    return size;
}

/// @brief Tells whether the first bytes are one character: what they decode to
///        is a character, and is encoded as the same bytes.
/// @param text Bytes to look at.
/// @param size How many of them.
bool is_character(Bytes text, std::size_t size)
{
    constexpr std::array<std::uint32_t, 5> kMask{0, 0x7F, 0x1F, 0x0F, 0x07};
    std::uint32_t value = text[0] & kMask[size];
    for (std::size_t i = 1; i < size; ++i)
        value = value << 6U | (text[i] & 0x3FU);
    if (value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF))
        return false;
    std::array<std::uint8_t, 4> again{};
    if (encode(value, again) != size)
        return false;
    for (std::size_t i = 0; i < size; ++i) {
        if (again[i] != text[i])
            return false;
    }
    return true;
}

/// @brief Tells whether a text is a sequence of characters.
bool is_utf8(Bytes text)
{
    while (!text.empty()) {
        std::size_t size = 1;
        while (size <= 4 && size <= text.size() && !is_character(text, size))
            ++size;
        if (size > 4 || size > text.size())
            return false;
        text = text.subspan(size);
    }
    return true;
}

/// @brief Compares the runtime with the reference.
/// @return Whether they agree.
bool agree(Bytes text)
{
    const auto good = static_cast<std::size_t>(slang_rt_utf8_prefix(
        text.data(), static_cast<std::int64_t>(text.size())));
    // What comes before the first wrong byte is text, and no more of it is.
    return (good == text.size()) == is_utf8(text) && is_utf8(text.first(good));
}

} // namespace

TEST_CASE("UTF-8 is recognized for every input of up to three bytes", "[runtime]")
{
    std::array<std::uint8_t, 3> text{};
    std::size_t wrong = 0;
    for (std::uint32_t n = 0; n < 1U << 24U; ++n) {
        text = {static_cast<std::uint8_t>(n >> 16U & 0xFFU),
                static_cast<std::uint8_t>(n >> 8U & 0xFFU),
                static_cast<std::uint8_t>(n & 0xFFU)};
        wrong += agree(text) ? 0U : 1U;
        if (n < 1U << 16U)
            wrong += agree(Bytes(text).subspan(1)) ? 0U : 1U;
        if (n < 1U << 8U)
            wrong += agree(Bytes(text).subspan(2)) ? 0U : 1U;
    }
    CHECK(wrong == 0);
}

TEST_CASE("UTF-8 is recognized for longer inputs of every kind", "[runtime]")
{
    // Both sides of every bound that the encoding has
    constexpr std::array<std::uint8_t, 24> kBytes{
        0x00, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0, 0xC1, 0xC2, 0xDF,
        0xE0, 0xE1, 0xEC, 0xED, 0xEE, 0xEF, 0xF0, 0xF1, 0xF3, 0xF4, 0xF5, 0xFF};
    std::size_t wrong = 0;
    for (const std::uint8_t a : kBytes)
        for (const std::uint8_t b : kBytes)
            for (const std::uint8_t c : kBytes)
                for (const std::uint8_t d : kBytes) {
                    const std::array four{a, b, c, d};
                    wrong += agree(four) ? 0U : 1U;
                    const std::array five{a, b, c, d, std::uint8_t{0x80}};
                    wrong += agree(five) ? 0U : 1U;
                }
    CHECK(wrong == 0);
    for (std::uint32_t value = 0; value <= 0x10FFFF; ++value) {
        std::array<std::uint8_t, 4> text{};
        const std::size_t size = encode(value, text);
        wrong += agree(Bytes(text).first(size)) ? 0U : 1U;
    }
    CHECK(wrong == 0);
}
