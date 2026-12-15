/// @file
/// @brief Helpers that compile a program and run its `main` in the JIT.

#ifndef SLANG_TESTS_CODEGEN_JIT_SUPPORT_HPP
#define SLANG_TESTS_CODEGEN_JIT_SUPPORT_HPP

#include <cstdint>
#include <expected>
#include <string>

#include "slang/codegen/pass_pipeline.hpp"

/// @brief Runs a program whose `main` returns an `i64`.
/// @param src Complete source, without imports.
/// @param opt Optimization level.
/// @return Result of `main`, or the stage that failed.
std::expected<std::int64_t, std::string>
jit_run_i64(std::string src,
            slang::codegen::OptLevel opt = slang::codegen::OptLevel::O0);

/// @brief Runs a program whose `main` returns a `String`.
/// @param src Complete source, without imports.
/// @return Result of `main`, or the stage that failed.
std::expected<std::string, std::string> jit_run_str(std::string src);

#endif // SLANG_TESTS_CODEGEN_JIT_SUPPORT_HPP
