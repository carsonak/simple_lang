/// @file
/// @brief Which files of a folder make up a program.
///
/// A file with `fun main` is a program. The files without one belong to every program of the
/// folder, and a program does not see the files of the others.

#ifndef SLANG_LIB_DRIVER_PROGRAM_FILES_HPP
#define SLANG_LIB_DRIVER_PROGRAM_FILES_HPP

#include "slang/module/module_graph.hpp"

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slang::driver {

/// @brief What belongs to a program besides the file that was named.
struct ProgramFiles {
  std::vector<std::filesystem::path> shared; ///< Files without a `main` in the same folder.
  /// Names that the other programs and the tests of the folder write, in order and each once. What
  /// only they use is not unused.
  std::vector<std::string> names_elsewhere;
};

/// @brief Tests whether a text declares a function `main` outside of any type.
/// @param text Source text, which may have errors.
/// @return `true` if it does.
[[nodiscard]] bool declares_main(std::string_view text);

/// @brief Finds the files that belong to a program.
/// @param entry The file that was named.
/// @return Those of its folder; none if they cannot be read.
[[nodiscard]] ProgramFiles files_beside(const std::filesystem::path& entry);

/// @brief Lists the programs of a folder.
/// @param folder The folder.
/// @return Its files with a `main`, by name; or why the folder cannot be read.
[[nodiscard]] std::expected<std::vector<std::filesystem::path>, std::string>
programs_in(const std::filesystem::path& folder);

/// @brief Finds the one program of a folder.
/// @param folder The folder.
/// @return Its file, or an error that names the programs when there are several.
[[nodiscard]] std::expected<std::filesystem::path, std::string>
only_program_in(const std::filesystem::path& folder);

/// @brief Finds the program of the project around the current directory.
/// @param cfg Where the project is, and what its `slang.toml` says.
/// @return The program that `entry` names or whose folder it names, or why there is none.
[[nodiscard]] std::expected<std::filesystem::path, std::string>
program_of_project(const module::ModuleSearchConfig& cfg);

} // namespace slang::driver

#endif // SLANG_LIB_DRIVER_PROGRAM_FILES_HPP
