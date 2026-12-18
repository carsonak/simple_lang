/// @file
/// @brief The cache of compiled modules, which makes every build incremental.

#ifndef SLANG_DRIVER_BUILD_CACHE_HPP
#define SLANG_DRIVER_BUILD_CACHE_HPP

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

#include "module_loader.hpp"
#include "slang/hir/hir.hpp"

namespace slang::driver {

/// @brief Finds the directory of the cache.
/// @return `$SLANG_CACHE_DIR`, else `$XDG_CACHE_HOME/slang`, else
///         `$HOME/.cache/slang`; empty when none of them is set.
[[nodiscard]] std::filesystem::path cache_directory();

/// @brief Gives each module a key that changes whenever its object would.
///
/// The key covers the module's files (names and contents), the keys of the
/// modules it imports, the compiler, and the options that change code. A
/// change to a module therefore makes its importers new as well.
class ModuleKeys {
public:
    /// @brief Prepares keys for the modules of one program.
    /// @param modules What the program imports.
    /// @param hir The checked program, for what only bodies show.
    /// @param options Every option that changes the code, in one text.
    ModuleKeys(const LoadedModules& modules, const hir::HirModule& hir,
               std::string options);

    /// @brief Returns the key of a module's object.
    /// @param module Canonical name of a module in the program.
    /// @return 64 hex digits.
    [[nodiscard]] const std::string& key(const std::string& module);

    /// @brief Returns the key of what importers of a module can see.
    ///
    /// That is its files with the bodies of ordinary functions left out
    /// (lines kept, since messages name them), whether each of its functions
    /// allocates or may wait, and the same for what it imports. A changed
    /// body leaves it alone, so the importers are reused.
    /// @param module Canonical name of a module in the program.
    /// @return 64 hex digits.
    [[nodiscard]] const std::string& interface_key(const std::string& module);

private:
    const LoadedModules& modules_;
    const hir::HirModule& hir_;
    std::string options_;
    std::map<std::string, std::string> keys_;
    std::map<std::string, std::string> interface_keys_;
};

/// @brief Blanks the bodies that importers of a file cannot see.
/// @param text Contents of the file.
/// @param program Its syntax tree.
/// @return @p text with the bodies of functions that are neither generic nor
///         methods of a generic type turned into spaces; newlines stay.
[[nodiscard]] std::string interface_text(std::string_view text,
                                         const ast::Program& program);

/// @brief Names the object of a module in the cache.
/// @param directory The cache.
/// @param key Key of the module.
/// @param bitcode Whether it is bitcode for ThinLTO, not machine code.
/// @return Where its object is, or would be.
[[nodiscard]] std::filesystem::path cached_object(const std::filesystem::path& directory,
                                                  const std::string& key,
                                                  bool bitcode = false);

/// @brief Names the executable that `slangc run` or `slangc test` builds for a
///        program, so that the next run overwrites it instead of adding one.
/// @param directory The cache.
/// @param program Path of the program's entry file, or what names the tests.
/// @param purpose `run` or `test`, which make different executables.
/// @return Where the executable goes, among the objects, so that trimming and
///         cleaning see it.
[[nodiscard]] std::filesystem::path cached_executable(const std::filesystem::path& directory,
                                                      std::string_view program,
                                                      std::string_view purpose);

/// @brief Where ThinLTO keeps the machine code of modules it linked before.
/// @param directory The cache.
/// @return A directory among the objects, so that trimming and cleaning see it.
[[nodiscard]] std::filesystem::path thin_cache(const std::filesystem::path& directory);

/// @brief Tells whether a cached object can be used.
/// @param object Path from cached_object().
/// @return `true` when it exists and starts like an object file or bitcode;
///         a file cut off or damaged is made again.
[[nodiscard]] bool usable_object(const std::filesystem::path& object);

/// @brief Marks a cached object as used now, so that trimming keeps it.
/// @param object Path from cached_object().
void touch_object(const std::filesystem::path& object);

/// @brief Removes the objects used longest ago until the cache holds at most
///        @p limit bytes.
/// @param directory The cache.
/// @param limit Bytes to keep.
void trim_cache(const std::filesystem::path& directory, std::uintmax_t limit);

/// @brief Bytes that a cache keeps: 1 GiB, room for the standard library
///        compiled with many sets of options.
inline constexpr std::uintmax_t kCacheLimit = 1ULL << 30U;

} // namespace slang::driver

#endif // SLANG_DRIVER_BUILD_CACHE_HPP
