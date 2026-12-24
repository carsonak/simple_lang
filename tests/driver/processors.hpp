/// @file
/// @brief Names of systems and processors for tests that have to run on every machine.
#ifndef SLANG_TESTS_DRIVER_PROCESSORS_HPP
#define SLANG_TESTS_DRIVER_PROCESSORS_HPP

namespace slang::driver_tests {

#if defined(__aarch64__)
inline constexpr const char* kThisSystem = "aarch64-linux-gnu";
inline constexpr const char* kOtherSystem = "x86_64-linux-gnu";
inline constexpr const char* kOtherArchitecture = "x86_64";
inline constexpr const char* kOtherProcessor = "x86-64-v3";
/// Every machine of this architecture can do what this one can.
inline constexpr const char* kPlainProcessor = "generic";
/// Has wider vectors than kPlainProcessor.
inline constexpr const char* kWideProcessor = "neoverse-v1";
/// Matches an addition of these wide vectors in what `objdump` prints.
inline constexpr const char* kWideAddition = "add[[:space:]]*z[0-9]*[.]d";
inline constexpr const char* kMisspelledProcessor = "neoverse-v9";
#else
inline constexpr const char* kThisSystem = "x86_64-linux-gnu";
inline constexpr const char* kOtherSystem = "aarch64-linux-gnu";
inline constexpr const char* kOtherArchitecture = "aarch64";
inline constexpr const char* kOtherProcessor = "cortex-a76";
/// Every machine of this architecture can do what this one can.
inline constexpr const char* kPlainProcessor = "x86-64";
/// Has wider vectors than kPlainProcessor.
inline constexpr const char* kWideProcessor = "x86-64-v3";
/// Matches an addition of these wide vectors in what `objdump` prints.
inline constexpr const char* kWideAddition = "vpaddq.*%ymm";
inline constexpr const char* kMisspelledProcessor = "x86-64-v9";
#endif

} // namespace slang::driver_tests

#endif // SLANG_TESTS_DRIVER_PROCESSORS_HPP
