/// @file
/// @brief Binary `.slmod` module interface cache serializer and deserializer.

#ifndef SLANG_MODULE_SLMOD_IO_HPP
#define SLANG_MODULE_SLMOD_IO_HPP

#include "slang/hir/fwd.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slang::module {

/// @brief Exported function signature metadata stored inside a `.slmod` binary cache.
struct SlmodFunction {
  std::string name = {};                ///< Canonical symbol name.
  std::vector<std::string> params = {}; ///< Parameter type spellings.
  std::string ret_type = {};            ///< Return type spelling.
  bool allocates = false;               ///< `true` when function receives implicit `Region*`.
  bool is_suspending = false;           ///< `true` when dual `$sync`/`$coro` entry exists.
  bool waits = false;                   ///< Waits on some path, not only in unknown functions.
  bool has_loop = false;     ///< `true` when `cor` can start a `$coro` copy because of a loop.
  bool hides_region = false; ///< `true` when return value may hide a region allocation.
  bool hides_one_coroutine = false; ///< `true` when return value may hide a single-coroutine value.
  bool hides_destructor = false;    ///< Return value may hide a destructor that uses references.
  /// Bit `i` is set when pointer parameter `i` is proven never to escape the call.
  std::uint64_t no_capture_params = 0;
};

/// @brief Exported struct signature metadata stored inside a `.slmod` binary cache.
struct SlmodStruct {
  std::string name = {};                                        ///< Canonical struct name.
  bool is_packed = false;                                       ///< Bit-packed layout flag.
  bool implements_drop = false;                                 ///< `Drop` implementation flag.
  std::vector<std::pair<std::string, std::string>> fields = {}; ///< `(name, type)` pairs.
};

/// @brief Compact binary interface artifact (`.slmod`) for partial and incremental builds.
struct SlmodArtifact {
  std::uint32_t format_version = 6;          ///< Binary schema version.
  std::string module_name = {};              ///< Canonical module identifier.
  std::uint64_t source_hash = 0;             ///< FNV-1a 64-bit hash of module sources.
  std::vector<SlmodStruct> structs = {};     ///< Public exported structs.
  std::vector<SlmodFunction> functions = {}; ///< Public exported functions.
};

/// @brief Computes a deterministic 64-bit FNV-1a hash of @p text for incremental `.slmod`
/// invalidation.
/// @param text Concatenated source bytes.
/// @return 64-bit FNV-1a digest.
[[nodiscard]] std::uint64_t compute_source_hash(std::string_view text) noexcept;

/// @brief Extracts public module interface metadata from a verified Typed hir::HirModule.
/// @param mod Lowered HirModule.
/// @param source_hash 64-bit source digest.
/// @return Populated SlmodArtifact.
[[nodiscard]] SlmodArtifact extract_slmod(const hir::HirModule& mod, std::uint64_t source_hash);

/// @brief Extracts a per-module sema summary (all non-generic functions of @p module_name) for
///        caching foreign (`std`/package) module effects across compilations.
/// @param mod Verified HirModule containing @p module_name.
/// @param module_name Canonical module name (e.g. `"std.core"`).
/// @param source_hash 64-bit source digest of @p module_name and its direct imports.
/// @return Populated SlmodArtifact.
[[nodiscard]] SlmodArtifact extract_slmod_summary(const hir::HirModule& mod,
                                                  std::string_view module_name,
                                                  std::uint64_t source_hash);

/// @brief Serializes @p artifact into a compact binary `.slmod` file on disk.
/// @param artifact Module interface metadata to write.
/// @param path Destination `.slmod` file path.
/// @return Empty expected on success, or an I/O error message.
[[nodiscard]] std::expected<void, std::string> write_slmod_file(const SlmodArtifact& artifact,
                                                                const std::filesystem::path& path);

/// @brief Loads and validates a binary `.slmod` interface artifact from disk.
/// @param path Source `.slmod` file path.
/// @return Deserialized SlmodArtifact on success, or a format/I/O error message.
[[nodiscard]] std::expected<SlmodArtifact, std::string>
read_slmod_file(const std::filesystem::path& path);

} // namespace slang::module

#endif // SLANG_MODULE_SLMOD_IO_HPP
