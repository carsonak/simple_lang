/// @file
/// @brief Reads and parses source files, those of `std` and of packages once in a process.

#ifndef SLANG_LIB_DRIVER_PARSED_FILES_HPP
#define SLANG_LIB_DRIVER_PARSED_FILES_HPP

#include "slang/diag/diagnostic.hpp"
#include "slang/parser/parser.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <string>

namespace slang::driver {

/// @brief Reads a whole file.
/// @param path File to open.
/// @return Its bytes, or why it could not be read.
[[nodiscard]] std::expected<std::string, std::string> read_file_contents(const std::string& path);

/// @brief A source file and its tree, which refers to the text.
struct ParsedFile {
  std::shared_ptr<const source::SourceBuffer> text; ///< What the file contains.
  std::shared_ptr<const parser::ParseResult> tree;  ///< Its tree, with the memory it is in.
};

/// @brief Reads and parses a file.
/// @param path File to open.
/// @param file_id Number that locations in the file get.
/// @param diag Receives the errors in the text.
/// @param logger Receives trace messages; may be null.
/// @return The file, or why it could not be read.
[[nodiscard]] std::expected<ParsedFile, std::string> parse_file(const std::filesystem::path& path,
                                                                std::uint32_t file_id,
                                                                diag::DiagnosticEngine& diag,
                                                                support::Logger* logger);

/// @brief Like parse_file(), but keeps the result, and gives it again while the file has not
///        changed. For `std` and packages, which one process may load for many programs.
/// @param path File to open.
/// @param file_id Number that locations in the file get. The same file with another number is
///        parsed again, since the tree holds locations.
/// @param diag Receives the errors in the text. A file with errors is not kept.
/// @param logger Receives trace messages; may be null.
/// @return The file, or why it could not be read.
/// @note Threads may call this at the same time.
[[nodiscard]] std::expected<ParsedFile, std::string>
parse_foreign_file(const std::filesystem::path& path, std::uint32_t file_id,
                   diag::DiagnosticEngine& diag, support::Logger* logger);

} // namespace slang::driver

#endif // SLANG_LIB_DRIVER_PARSED_FILES_HPP
