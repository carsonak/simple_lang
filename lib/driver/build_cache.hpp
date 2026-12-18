/// @file
/// @brief The cache of compiled modules, which makes every build incremental.

#ifndef SLANG_DRIVER_BUILD_CACHE_HPP
#define SLANG_DRIVER_BUILD_CACHE_HPP

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

#include "module_loader.hpp"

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
    /// @param options Every option that changes the code, in one text.
    ModuleKeys(const LoadedModules& modules, std::string options);

    /// @brief Returns the key of a module.
    /// @param module Canonical name of a module in the program.
    /// @return 64 hex digits.
    [[nodiscard]] const std::string& key(const std::string& module);

private:
    const LoadedModules& modules_;
    std::string options_;
    std::map<std::string, std::string> keys_;
};

/// @brief Names the object of a module in the cache.
/// @param directory The cache.
/// @param key Key of the module.
/// @return Where its object is, or would be.
[[nodiscard]] std::filesystem::path cached_object(const std::filesystem::path& directory,
                                                  const std::string& key);

/// @brief Tells whether a cached object can be used.
/// @param object Path from cached_object().
/// @return `true` when it exists and starts like an object file; a file cut
///         off or damaged is made again.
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
