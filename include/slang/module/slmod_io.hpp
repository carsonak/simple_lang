/// @file
/// @brief Binary `.slmod` module interface cache serializer and deserializer.

#ifndef SLANG_MODULE_SLMOD_IO_HPP
#define SLANG_MODULE_SLMOD_IO_HPP

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "slang/hir/hir.hpp"

namespace slang::module {

/// @brief Exported function signature metadata stored inside a `.slmod` binary cache.
struct SlmodFunction {
    std::string name = {};            ///< Canonical symbol name.
    std::vector<std::string> params = {}; ///< Parameter type spellings.
    std::string ret_type = {};        ///< Return type spelling.
    bool allocates = false;           ///< `true` when function receives implicit `Region*`.
    bool is_suspending = false;       ///< `true` when dual `$sync`/`$coro` entry exists.
};

/// @brief Exported struct signature metadata stored inside a `.slmod` binary cache.
struct SlmodStruct {
    std::string name = {};            ///< Canonical struct name.
    bool is_packed = false;           ///< Bit-packed layout flag.
    bool implements_drop = false;     ///< `Drop` implementation flag.
    std::vector<std::pair<std::string, std::string>> fields = {}; ///< `(name, type)` pairs.
};

/// @brief Compact binary interface artifact (`.slmod`) for partial and incremental builds.
struct SlmodArtifact {
    std::uint32_t format_version = 1;       ///< Binary schema version.
    std::string module_name = {};           ///< Canonical module identifier.
    std::uint64_t source_hash = 0;          ///< FNV-1a 64-bit hash of module sources.
    std::vector<SlmodStruct> structs = {};  ///< Public exported structs.
    std::vector<SlmodFunction> functions = {}; ///< Public exported functions.
};

/// @brief Computes a deterministic 64-bit FNV-1a hash of @p text for incremental `.slmod` invalidation.
/// @param text Concatenated source bytes.
/// @return 64-bit FNV-1a digest.
[[nodiscard]] std::uint64_t compute_source_hash(std::string_view text) noexcept;

/// @brief Extracts public module interface metadata from a verified Typed hir::HirModule.
/// @param mod Lowered HirModule.
/// @param source_hash 64-bit source digest.
/// @return Populated SlmodArtifact.
[[nodiscard]] SlmodArtifact
extract_slmod(const hir::HirModule& mod, std::uint64_t source_hash);

/// @brief Serializes @p artifact into a compact binary `.slmod` file on disk.
/// @param artifact Module interface metadata to write.
/// @param path Destination `.slmod` file path.
/// @return Empty expected on success, or an I/O error message.
[[nodiscard]] std::expected<void, std::string>
write_slmod_file(const SlmodArtifact& artifact,
                 const std::filesystem::path& path);

/// @brief Loads and validates a binary `.slmod` interface artifact from disk.
/// @param path Source `.slmod` file path.
/// @return Deserialized SlmodArtifact on success, or a format/I/O error message.
[[nodiscard]] std::expected<SlmodArtifact, std::string>
read_slmod_file(const std::filesystem::path& path);

} // namespace slang::module

#endif // SLANG_MODULE_SLMOD_IO_HPP
