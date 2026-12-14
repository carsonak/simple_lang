/// @file
/// @brief Zero-dependency `slang.lock` third-party package lockfile parser.

#ifndef SLANG_MODULE_LOCKFILE_HPP
#define SLANG_MODULE_LOCKFILE_HPP

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slang::module {

/// @brief Single third-party package entry recorded in `slang.lock`.
struct LockPackage {
    std::string name;              ///< Package identifier (`name = "acme_crypto"`).
    std::string version;           ///< Semantic version string (`version = "0.4.1"`).
    std::string root;              ///< Source root path relative to project root.
    std::vector<std::string> deps; ///< Transitive package dependencies.
};

/// @brief Parsed contents of a `slang.lock` metadata file.
struct Lockfile {
    std::uint32_t version = 1;           ///< Lockfile schema version (`version = 1`).
    std::vector<LockPackage> packages;   ///< Pre-fetched package entries.
};

/// @brief Parses a `slang.lock` TOML document from an in-memory string.
/// @param content Raw TOML lockfile text.
/// @return Parsed Lockfile on success, or a line-annotated error message.
[[nodiscard]] std::expected<Lockfile, std::string>
parse_lockfile(std::string_view content);

/// @brief Loads and parses a `slang.lock` file from disk without throwing exceptions.
/// @param path Path to `slang.lock`.
/// @return Parsed Lockfile on success, or an I/O / parse error message.
[[nodiscard]] std::expected<Lockfile, std::string>
load_lockfile_file(const std::filesystem::path& path);

} // namespace slang::module

#endif // SLANG_MODULE_LOCKFILE_HPP
