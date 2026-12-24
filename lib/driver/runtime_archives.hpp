/// @file
/// @brief Finds the runtime library that a program is linked with.

#ifndef SLANG_DRIVER_RUNTIME_ARCHIVES_HPP
#define SLANG_DRIVER_RUNTIME_ARCHIVES_HPP

#include "slang/codegen/pass_pipeline.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace slang::driver {

/// @brief Finds the archives that a program is linked with.
///
/// Looks in the directory `SLANG_LIB_DIR`, in this build, and beside an installed `slangc`. The
/// archives of another system are in a directory below that has the system's name, so that those of
/// several systems can lie side by side.
/// @param sanitizer What the program is checked with.
/// @param target `--target` as it was written, or empty for this machine. The full name that LLVM
///               gives the system works for the directory too.
/// @return The archives, or a message that names what is missing and where it belongs.
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, std::string>
find_runtime_archives(codegen::Sanitizer sanitizer, const std::string& target);

} // namespace slang::driver

#endif // SLANG_DRIVER_RUNTIME_ARCHIVES_HPP
