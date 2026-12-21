/// @file
/// @brief Finds, reads, and orders the modules that a program imports.

#ifndef SLANG_LIB_DRIVER_MODULE_LOADER_HPP
#define SLANG_LIB_DRIVER_MODULE_LOADER_HPP

#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "test_command.hpp"
#include "slang/ast/fwd.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/module/module_graph.hpp"
#include "slang/parser/parser.hpp"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"

namespace slang::driver {

/// @brief Reads a whole file.
/// @param path File to open.
/// @return Its bytes, or why it could not be read.
[[nodiscard]] std::expected<std::string, std::string>
read_file_contents(const std::string& path);

/// @brief Returns the directory of the running `slangc`.
/// @return The directory, or an empty path when the system does not tell.
[[nodiscard]] std::filesystem::path get_self_exe_dir();

/// @brief Finds `slang.toml`, `slang.lock`, and std for a program.
/// @param entry_dir Directory of the entry file.
/// @param std_override Value of `--std-path`, or empty.
/// @return Where imports are looked up.
[[nodiscard]] module::ModuleSearchConfig
build_search_config(const std::filesystem::path& entry_dir,
                    std::string_view std_override);

/// @brief The modules that a program imports, with everything they refer to.
struct LoadedModules {
    /// Files; the one with `file_id()` N is at N - 1.
    std::vector<std::shared_ptr<const source::SourceBuffer>> buffers;
    std::vector<std::shared_ptr<const parser::ParseResult>> parsed; ///< Trees of the files.
    std::vector<sema::ImportedModule> imports; ///< A module comes after its own imports.
    /// Files of `std` and of packages, which the program's author did not
    /// write; their warnings are not shown. `std` counts as written when its
    /// tests are run.
    std::set<std::uint32_t> foreign_files;
    /// Modules that each module imports itself, by canonical name.
    std::map<std::string, std::vector<std::string>> direct_imports;
    /// Files of each module, by canonical name, as `file_id()`s.
    std::map<std::string, std::vector<std::uint32_t>> module_files;
};

/// @brief Reads and parses every module that a program needs.
/// @param entry_prog Parsed entry file.
/// @param entry_dir Directory of the entry file.
/// @param std_override Value of `--std-path`, or empty.
/// @param logger Receives trace messages; may be null.
/// @param diag Receives the errors, located in the files of @p out.
/// @param out Receives the modules; incomplete when there was an error.
void load_imported_modules(const ast::Program& entry_prog,
                           const std::filesystem::path& entry_dir,
                           std::string_view std_override,
                           support::Logger* logger,
                           diag::DiagnosticEngine& diag, LoadedModules& out);

/// @brief Reads and parses modules with their test files, and what they need.
/// @param tests Modules to test.
/// @param cfg Where imports are looked up.
/// @param logger Receives trace messages; may be null.
/// @param diag Receives the errors, located in the files of @p out.
/// @param out Receives the modules; incomplete when there was an error.
void load_test_modules(std::span<const TestModule> tests,
                       const module::ModuleSearchConfig& cfg,
                       support::Logger* logger, diag::DiagnosticEngine& diag,
                       LoadedModules& out);

} // namespace slang::driver

#endif // SLANG_LIB_DRIVER_MODULE_LOADER_HPP
