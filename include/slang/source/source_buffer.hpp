/// @file
/// @brief Immutable source buffer and source location/span representations.

#ifndef SLANG_SOURCE_SOURCE_BUFFER_HPP
#define SLANG_SOURCE_SOURCE_BUFFER_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "slang/support/compiler.h"

namespace slang {
/// @brief Source file storage, line indexing, and character streaming utilities.
namespace source {

/// @brief 1-based line and column paired with a 0-based byte offset.
struct SourceLocation {
    std::size_t line = 1;   ///< 1-based line number.
    std::size_t column = 1; ///< 1-based byte column within the line.
    std::size_t offset = 0; ///< 0-based byte offset from the start of the buffer.
    std::uint32_t file = 0; ///< file_id() of the buffer, `0` for the main file.

    /// @brief Compares two source locations for exact equality.
    /// @return `true` if line, column, offset, and file all match.
    friend bool operator==(const SourceLocation&,
                           const SourceLocation&) = default;
};

/// @brief Byte span anchored at a starting SourceLocation.
struct SourceSpan {
    SourceLocation start;   ///< Inclusive starting position of the span.
    std::size_t length = 1; ///< Length in bytes (clamped to at least 1 when rendered).

    /// @brief Compares two source spans for exact equality.
    /// @return `true` if start location and length match.
    friend bool operator==(const SourceSpan&, const SourceSpan&) = default;
};

/// @brief Immutable named source buffer with precomputed O(1) line slicing.
/// @invariant `line_starts_` always contains at least one entry (`0`).
class SourceBuffer {
public:
    /// @brief Constructs a source buffer and builds its line-start offset index.
    /// @param name Display filename or virtual buffer name (e.g., `"<stdin>"`).
    /// @param content Full UTF-8 / byte content of the source unit.
    /// @param file_id Number that tells this file from others of one compilation.
    SourceBuffer(std::string name, std::string content,
                 std::uint32_t file_id = 0);

    /// @brief Returns the number stored in every location in this buffer.
    /// @return Identifier given at construction.
    [[nodiscard]] std::uint32_t file_id() const noexcept { return file_id_; }

    /// @brief Returns the buffer's display name.
    /// @return View of the filename or virtual source name.
    [[nodiscard]] std::string_view name() const noexcept SLANG_LIFETIMEBOUND
    {
        return name_;
    }

    /// @brief Returns the full raw source text.
    /// @return View of the entire buffer content.
    [[nodiscard]] std::string_view content() const noexcept SLANG_LIFETIMEBOUND
    {
        return content_;
    }

    /// @brief Returns the buffer size in bytes.
    /// @return Total number of bytes in content().
    [[nodiscard]] std::size_t size() const noexcept { return content_.size(); }

    /// @brief Reports whether the buffer contains zero bytes.
    /// @return `true` if size() is zero.
    [[nodiscard]] bool empty() const noexcept { return content_.empty(); }

    /// @brief Returns the number of indexed lines in the buffer.
    /// @return Total line count (always at least 1).
    [[nodiscard]] std::size_t line_count() const noexcept
    {
        return line_starts_.size();
    }

    /// @brief Retrieves a single line without trailing `\\r` or `\\n` characters.
    /// @param one_based_line 1-based line number to slice.
    /// @return View of the line text, or an empty view if out of range.
    [[nodiscard]] std::string_view
    line_text(std::size_t one_based_line) const noexcept SLANG_LIFETIMEBOUND;

    /// @brief Maps a 0-based byte offset to its 1-based line and column in O(log N).
    /// @param offset Byte offset into content() (clamped to size() if past EOF).
    /// @return Corresponding SourceLocation.
    [[nodiscard]] SourceLocation
    location_for_offset(std::size_t offset) const noexcept;

private:
    std::string name_;
    std::string content_;
    std::vector<std::size_t> line_starts_;
    std::uint32_t file_id_ = 0;
};

} // namespace source
} // namespace slang

#endif // SLANG_SOURCE_SOURCE_BUFFER_HPP
