/// @file
/// @brief What the fuzzers check, usable without a fuzzer.

#ifndef SLANG_TESTS_FUZZ_TARGETS_HPP
#define SLANG_TESTS_FUZZ_TARGETS_HPP

#include <string>
#include <string_view>

#include "generator.hpp"

namespace slang::fuzz {

/// @brief Runs a valid program without optimization and with `-O3`, and
///        compares what it does.
///
/// One program in sixteen also runs with `--asan`.
/// @param source Program that must be accepted and end with status 0.
/// @return What is wrong, or an empty string.
[[nodiscard]] std::string check_program(const std::string& source);

/// @brief Tells whether the compiler finds no error in a program, in this
///        process and without translating it.
/// @param source The program.
[[nodiscard]] bool is_accepted(const std::string& source);

/// @brief Runs an accepted program about references without optimization, with
///        `-O3`, and with `--asan`.
///
/// It may stop with a runtime error (`RTxxxx`), but then always the same one,
/// and must not read memory that is gone.
/// @param source Program from generate_references().
/// @return What is wrong, or an empty string.
[[nodiscard]] std::string check_references(const std::string& source);

/// @brief Compiles any text, in this process, up to verified LLVM IR.
///
/// The compiler may reject it, but must not crash, hang, or accept it and then
/// fail to make correct IR. A crash ends this process.
/// @param text Anything.
/// @return What is wrong, or an empty string.
[[nodiscard]] std::string check_text(const std::string& text);

/// @brief Changes the tokens of a text: removes, repeats, swaps, or replaces
///        some, or inserts tokens of another text.
/// @param text Text to change.
/// @param other Where new tokens come from; may be empty.
/// @param choices Decides what changes.
/// @return The changed text.
[[nodiscard]] std::string change_tokens(std::string_view text,
                                        std::string_view other, Choices& choices);

} // namespace slang::fuzz

#endif // SLANG_TESTS_FUZZ_TARGETS_HPP
