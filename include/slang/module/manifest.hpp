/// @file
/// @brief Zero-dependency `slang.toml` project manifest parser.

#ifndef SLANG_MODULE_MANIFEST_HPP
#define SLANG_MODULE_MANIFEST_HPP

#include <expected>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace slang {
/// @brief Project manifests, directory-as-module discovery, and `.slmod` caches.
namespace module {

/// @brief Parsed contents of a `slang.toml` workspace/package manifest.
struct Manifest {
    std::string package_name;                    ///< `[package] name` identifier.
    std::string edition = "2026";                ///< Toolchain language edition.
    std::string entry = "src";                   ///< Entry module directory relative to manifest.
    std::vector<std::string> search_paths;       ///< `[paths] roots = [...]` module search roots.
    std::map<std::string, std::string> deps;     ///< `[dependencies] name = "path_or_ver"`.
    std::string cache_dir;   ///< `[cache] dir`, relative to the manifest; empty for none.
    std::string cache_limit; ///< `[cache] limit`, such as `2G`; empty for none.
};

/// @brief Parses a `slang.toml` document from an in-memory string.
/// @param content Raw TOML source text.
/// @return Parsed Manifest on success, or a line-annotated error message.
[[nodiscard]] std::expected<Manifest, std::string>
parse_manifest(std::string_view content);

/// @brief Loads and parses a `slang.toml` file from disk without throwing exceptions.
/// @param path Path to `slang.toml`.
/// @return Parsed Manifest on success, or an I/O / parse error message.
[[nodiscard]] std::expected<Manifest, std::string>
load_manifest_file(const std::filesystem::path& path);

} // namespace module
} // namespace slang

#endif // SLANG_MODULE_MANIFEST_HPP
