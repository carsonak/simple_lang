/// @file
/// @brief Reading, parsing, and keeping source files.

#include "parsed_files.hpp"

#include "slang/support/format.hpp"

#include <compare>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <system_error>
#include <utility>

namespace slang::driver {

namespace {

/// @brief What tells one version of a file from another.
struct FileVersion {
  std::filesystem::file_time_type written; ///< When it was last written.
  std::uintmax_t bytes = 0;                ///< Its size.

  bool operator==(const FileVersion&) const = default;
};

/// @brief Looks up the version of a file on disk.
/// @param path The file.
/// @return Its version, or nothing when the system does not tell.
std::optional<FileVersion> version_of(const std::filesystem::path& path) {
  std::error_code ec;
  FileVersion version{.written = std::filesystem::last_write_time(path, ec)};
  if (ec)
    return std::nullopt;
  version.bytes = std::filesystem::file_size(path, ec);
  if (ec)
    return std::nullopt;
  return version;
}

/// @brief Files that were parsed without an error, for all threads of the process.
class ParsedFileCache {
public:
  /// @brief Finds a file.
  /// @param path Its path.
  /// @param file_id Number in its locations.
  /// @param version Version on disk.
  /// @return The file, or nothing when it is not kept or has changed since.
  std::optional<ParsedFile> find(const std::string& path, std::uint32_t file_id,
                                 const FileVersion& version) {
    const std::scoped_lock lock(mutex_);
    const auto it = entries_.find(Key{path, file_id});
    if (it == entries_.end() || it->second.version != version)
      return std::nullopt;
    return it->second.file;
  }

  /// @brief Keeps a file, in place of an older version of it.
  /// @param path Its path.
  /// @param file_id Number in its locations.
  /// @param version Version that was parsed.
  /// @param file The file.
  void keep(const std::string& path, std::uint32_t file_id, const FileVersion& version,
            const ParsedFile& file) {
    const std::scoped_lock lock(mutex_);
    entries_.insert_or_assign(Key{path, file_id}, Entry{.version = version, .file = file});
  }

private:
  /// @brief A file under one number.
  struct Key {
    std::string path;
    std::uint32_t file_id;

    auto operator<=>(const Key&) const = default;
  };

  /// @brief A kept file.
  struct Entry {
    FileVersion version;
    ParsedFile file;
  };

  std::mutex mutex_;
  std::map<Key, Entry> entries_;
};

/// @brief Returns the cache of the process.
/// @return The one cache.
ParsedFileCache& parsed_file_cache() {
  static ParsedFileCache cache;
  return cache;
}

} // namespace

std::expected<std::string, std::string> read_file_contents(const std::string& path) {
  // Reading a directory as a stream fails with an exception, not an error.
  std::error_code ec;
  if (std::filesystem::is_directory(path, ec))
    return std::unexpected(support::format("'{}' is a directory; name a .sl file in it", path));
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return std::unexpected(support::format("failed to open '{}'", path));

  std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (file.bad())
    return std::unexpected(support::format("failed to read '{}'", path));
  return content;
}

std::expected<ParsedFile, std::string> parse_file(const std::filesystem::path& path,
                                                  std::uint32_t file_id,
                                                  diag::DiagnosticEngine& diag,
                                                  support::Logger* logger) {
  auto content = read_file_contents(path.string());
  if (!content)
    return std::unexpected(std::move(content.error()));
  ParsedFile file{.text = std::make_shared<const source::SourceBuffer>(
                      path.string(), *std::move(content), file_id),
                  .tree = nullptr};
  file.tree = std::make_shared<const parser::ParseResult>(
      parser::Parser(*file.text, diag, logger).parse_program());
  return file;
}

std::expected<ParsedFile, std::string> parse_foreign_file(const std::filesystem::path& path,
                                                          std::uint32_t file_id,
                                                          diag::DiagnosticEngine& diag,
                                                          support::Logger* logger) {
  // Looked up before reading: a file that is written in between is then parsed again next time
  const std::optional<FileVersion> version = version_of(path);
  if (!version)
    return parse_file(path, file_id, diag, logger);
  if (auto kept = parsed_file_cache().find(path.string(), file_id, *version))
    return *std::move(kept);
  const std::size_t errors_before = diag.diagnostics().size();
  auto file = parse_file(path, file_id, diag, logger);
  if (file && diag.diagnostics().size() == errors_before)
    parsed_file_cache().keep(path.string(), file_id, *version, *file);
  return file;
}

} // namespace slang::driver
