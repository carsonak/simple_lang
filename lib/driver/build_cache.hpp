/// @file
/// @brief The cache of compiled modules, which makes every build incremental.

#ifndef SLANG_DRIVER_BUILD_CACHE_HPP
#define SLANG_DRIVER_BUILD_CACHE_HPP

#include "module_loader.hpp"

#include "slang/hir/fwd.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>

namespace slang::driver {

/// @brief Bytes that a cache keeps unless told otherwise: 1 GiB, room for the standard library
///        compiled with many sets of options.
inline constexpr std::uintmax_t kCacheLimit = 1ULL << 30U;

/// @brief Where the cache is and how large it may grow.
struct CacheSettings {
  std::filesystem::path directory;    ///< Empty when there is no cache.
  std::uintmax_t limit = kCacheLimit; ///< Bytes it keeps.
};

/// @brief Reads a size such as `512M`, `2G`, `100K` or `4096`.
/// @param text The size; suffixes count in powers of 1024.
/// @return The bytes, or nothing when @p text is no size.
[[nodiscard]] std::optional<std::uintmax_t> parse_size(std::string_view text);

/// @brief Finds the cache's settings. Each comes from the first place that gives it: the option,
///        the environment, `[cache]` in `slang.toml`.
/// @param dir_option Value of `--cache-dir`, or empty.
/// @param limit_option Value of `--cache-limit`, or empty.
/// @param project The project's `slang.toml` and its directory.
/// @return The settings; the directory defaults to `$XDG_CACHE_HOME/slang`, else
///         `$HOME/.cache/slang`, the limit to kCacheLimit. An error names a limit that is no size.
[[nodiscard]] std::expected<CacheSettings, std::string>
cache_settings(std::string_view dir_option, std::string_view limit_option,
               const module::ModuleSearchConfig& project);

/// @brief What a cache holds.
struct CacheContents {
  std::uintmax_t bytes = 0; ///< Size of its files.
  std::size_t files = 0;    ///< Objects, bitcode and executables.
};

/// @brief Counts what the cache holds.
/// @param directory The cache.
/// @return Its size and number of files.
[[nodiscard]] CacheContents cache_contents(const std::filesystem::path& directory);

/// @brief Carries out `slangc cache`.
/// @param cache The cache's settings.
/// @param clean Empty the cache.
/// @param trim Trim it to its limit.
/// @param out Receives where the cache is and what it holds.
/// @param err Receives errors.
/// @return Exit status.
int cache_command(const CacheSettings& cache, bool clean, bool trim, std::ostream& out,
                  std::ostream& err);

/// @brief Names the running compiler, so that nothing in the cache outlives a change of it.
/// @return Version, and path, size and time of the running executable; its contents would take
/// longer
///         to read than most builds.
[[nodiscard]] std::string compiler_identity();

/// @brief Gives each module a key that changes whenever its object would.
///
/// The key covers the module's files (names and contents), the keys of the modules it imports, the
/// compiler, and the options that change code. A change to a module therefore makes its importers
/// new as well.
class ModuleKeys {
public:
  /// @brief Prepares keys for the modules of one program.
  /// @param modules What the program imports.
  /// @param hir The checked program, for what only bodies show.
  /// @param options Every option that changes the code, in one text.
  ModuleKeys(const LoadedModules& modules, const hir::HirModule& hir, std::string options);

  /// @brief Returns the key of a module's object.
  /// @param module Canonical name of a module in the program.
  /// @return 64 hex digits.
  [[nodiscard]] const std::string& key(const std::string& module);

  /// @brief Returns the key of what importers of a module can see.
  ///
  /// That is its files with the bodies of ordinary functions left out (lines kept, since messages
  /// name them), whether each of its functions allocates or may wait and how much it works at
  /// most, and the same for what it imports. A changed body leaves it alone, so the importers are
  /// reused.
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
/// @return @p text with the bodies of functions that are neither generic nor methods of a generic
///         type turned into spaces; newlines stay.
[[nodiscard]] std::string interface_text(std::string_view text, const ast::Program& program);

/// @brief Names the object of a module in the cache.
/// @param directory The cache.
/// @param key Key of the module.
/// @param bitcode Whether it is bitcode for ThinLTO, not machine code.
/// @return Where its object is, or would be.
[[nodiscard]] std::filesystem::path cached_object(const std::filesystem::path& directory,
                                                  const std::string& key, bool bitcode = false);

/// @brief Names the executable that `slangc run` builds for a program, so that the next run with
/// the
///        same options overwrites it instead of adding one.
/// @param directory The cache.
/// @param program Path of the program's entry file.
/// @param options Every option that changes the executable, as text: runs that differ in one have
/// an
///        executable each.
/// @return Where the executable goes, among the objects, so that trimming and cleaning see it.
[[nodiscard]] std::filesystem::path cached_executable(const std::filesystem::path& directory,
                                                      std::string_view program,
                                                      std::string_view options);

/// @brief Where ThinLTO keeps the machine code of modules it linked before.
/// @param directory The cache.
/// @return A directory among the objects, so that trimming and cleaning see it.
[[nodiscard]] std::filesystem::path thin_cache(const std::filesystem::path& directory);

/// @brief Tells whether a cached object can be used.
/// @param object Path from cached_object().
/// @return `true` when it exists and its parts are all there, as object file or bitcode; a file
/// that
///         was cut off is made again.
[[nodiscard]] bool usable_object(const std::filesystem::path& object);

/// @brief Marks a cached object as used now, so that trimming keeps it.
/// @param object Path from cached_object().
void touch_object(const std::filesystem::path& object);

/// @brief Removes the objects used longest ago until the cache holds at most @p limit bytes.
/// @param directory The cache.
/// @param limit Bytes to keep.
/// @param in_use Files that are still needed; they stay, even above the limit.
void trim_cache(const std::filesystem::path& directory, std::uintmax_t limit,
                std::span<const std::filesystem::path> in_use = {});

} // namespace slang::driver

#endif // SLANG_DRIVER_BUILD_CACHE_HPP
