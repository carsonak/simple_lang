/// @file
/// @brief The format specifiers that fit a value (rule `format.fit`).

#include "specifiers.hpp"

#include <array>
#include <string_view>

namespace slang::fuzz {

std::string make_specifier(Choices& choices, Formatted value)
{
    if (!choices.chance(50))
        return {};
    const bool is_number = value != Formatted::Other;
    // `r` takes no precision, and `#` only the letter of a base.
    std::string_view letters = "r";
    if (value == Formatted::Integer)
        letters = "rdxXboz";
    else if (value == Formatted::Fraction)
        letters = "rfeE";
    std::string letter;
    if (choices.below(2) != 0)
        letter = letters[choices.below(
            static_cast<std::uint32_t>(letters.size()))];

    std::string spec = ":";
    const bool has_width = choices.below(4) != 0;
    const bool has_zeros = is_number && has_width && choices.below(3) == 0;
    if (!has_zeros && choices.below(2) != 0) {
        constexpr std::array<std::string_view, 6> kFills{"",  "*", "0",
                                                         "<", "é", "😀"};
        spec += kFills[choices.below(kFills.size())];
        spec += "<>^"[choices.below(3)];
    }
    if (is_number && choices.below(3) == 0)
        spec += "+ "[choices.below(2)];
    if (value == Formatted::Integer && !letter.empty() &&
        std::string_view("xXboz").contains(letter) && choices.below(2) != 0)
        spec += '#';
    if (has_zeros)
        spec += '0';
    if (has_width)
        spec += std::to_string(1 + choices.below(80));
    if (value == Formatted::Fraction && letter != "r" && choices.below(2) != 0)
        spec += "." + std::to_string(choices.below(20));
    spec += letter;
    return spec == ":" ? std::string{} : spec;
}

} // namespace slang::fuzz
