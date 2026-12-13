/// @file
/// @brief Byte-safe lookahead character reader over buffers and streams.

#ifndef SLANG_SOURCE_SOURCE_READER_HPP
#define SLANG_SOURCE_SOURCE_READER_HPP

#include <cstddef>
#include <istream>
#include <optional>
#include <string>
#include <string_view>

#include "slang/source/source_buffer.hpp"

namespace slang::source {

/// @brief Byte/character reader supporting zero-copy SourceBuffer views and `std::istream`.
/// @note Uses `std::optional<char>` so byte `0xFF` is never confused with EOF.
class SourceReader {
public:
    /// @brief Constructs a zero-copy reader over an existing SourceBuffer.
    /// @param buffer Source buffer whose lifetime must exceed this reader.
    explicit SourceReader(const SourceBuffer& buffer) noexcept;

    /// @brief Constructs a buffered streaming reader over @p stream.
    /// @param stream Input stream whose lifetime must exceed this reader.
    explicit SourceReader(std::istream& stream);

    /// @brief Peeks @p lookahead bytes ahead without advancing the cursor.
    /// @param lookahead 0-based lookahead distance (`0` peeks the next byte).
    /// @return Character at `current + lookahead`, or `std::nullopt` past EOF.
    [[nodiscard]] std::optional<char> peek(std::size_t lookahead = 0);

    /// @brief Consumes and returns the next byte, updating line, column, and offset.
    /// @return Consumed character, or `std::nullopt` at EOF.
    std::optional<char> advance();

    /// @brief Reads up to the next newline, stripping trailing `\\r` / `\\n`.
    /// @return Next line string, or `std::nullopt` if already at EOF.
    [[nodiscard]] std::optional<std::string> read_line();

    /// @brief Returns the current 1-based line/column and 0-based byte offset.
    /// @return Current cursor SourceLocation.
    [[nodiscard]] SourceLocation location() const noexcept { return loc_; }

    /// @brief Reports whether the reader has reached end-of-input.
    /// @return `true` if no more bytes are available.
    [[nodiscard]] bool eof() noexcept;

private:
    bool ensure_buffered(std::size_t needed);

    std::string_view view_;
    std::istream* stream_ = nullptr;
    std::string stream_buf_;
    std::size_t pos_ = 0;
    bool stream_eof_ = false;
    SourceLocation loc_{};
};

} // namespace slang::source

#endif // SLANG_SOURCE_SOURCE_READER_HPP
