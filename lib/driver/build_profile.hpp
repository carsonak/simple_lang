/// @file
/// @brief Options from a profile and from `slang.toml` (`[build]`, `[profile.<name>]`).

#ifndef SLANG_LIB_DRIVER_BUILD_PROFILE_HPP
#define SLANG_LIB_DRIVER_BUILD_PROFILE_HPP

#include "slang/driver/driver.hpp"
#include "slang/module/manifest.hpp"

#include <expected>
#include <string>

namespace slang::driver {

/// @brief Sets the options that the command line leaves open from the chosen
///        profile and `slang.toml`.
///
/// What wins, first to last: the command line, the profile in `slang.toml`,
/// `[build]`, the built-in profile (`dev`: nothing beyond the defaults;
/// `release`: `-O2`, `--trace=names`), the defaults.
/// @param opts Options as parsed; changed in place.
/// @param manifest The project's `slang.toml`, or null outside a project.
/// @return Nothing, or why the profile or a setting is wrong.
[[nodiscard]] std::expected<void, std::string>
apply_build_settings(DriverOptions& opts, const module::Manifest* manifest);

/// @brief Chooses the system and processor that code is made for, from
///        `--target` and `--target-cpu` as settled.
/// @param opts The options.
/// @return Nothing, or why they cannot be used: an unknown name, or a command
///         that would run or link code for another system.
[[nodiscard]] std::expected<void, std::string> select_code_target(const DriverOptions& opts);

} // namespace slang::driver

#endif // SLANG_LIB_DRIVER_BUILD_PROFILE_HPP
