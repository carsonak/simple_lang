/// @file
/// @brief Makes valid programs that print what they compute.

#ifndef SLANG_TESTS_FUZZ_GENERATOR_HPP
#define SLANG_TESTS_FUZZ_GENERATOR_HPP

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace slang::fuzz {

/// @brief Answers the questions of the generator from a string of bytes.
///
/// A fuzzer that changes the bytes changes the program. When they run out,
/// every answer is 0, for which the generator takes the simplest alternative,
/// so each program is finite.
class Choices {
public:
    /// @brief Reads from @p bytes, which must live as long as this object.
    explicit Choices(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    /// @brief Picks a number.
    /// @param count Number of alternatives, at least 1.
    /// @return A number below @p count.
    std::uint32_t below(std::uint32_t count);

    /// @brief Answers yes or no; no when the bytes have run out.
    /// @param percent How likely yes is.
    bool chance(std::uint32_t percent);

    /// @brief Reads up to eight bytes as a number.
    std::uint64_t bits(std::size_t bytes);

    /// @brief Tells whether all bytes have been used.
    [[nodiscard]] bool empty() const { return at_ >= bytes_.size(); }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t at_ = 0;
};

/// @brief Makes a program that the compiler must accept, that ends after a
///        bounded number of steps, does not trap, and prints the same however
///        it is optimized.
/// @param choices Decides what is in it.
/// @return Its source.
[[nodiscard]] std::string generate_program(Choices& choices);

} // namespace slang::fuzz

#endif // SLANG_TESTS_FUZZ_GENERATOR_HPP
