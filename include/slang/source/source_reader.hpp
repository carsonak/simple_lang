#ifndef SLANG_SOURCE_SOURCE_READER_HPP
#define SLANG_SOURCE_SOURCE_READER_HPP

#include <cstddef>
#include <istream>
#include <optional>
#include <string>
#include <string_view>

#include "slang/source/source_buffer.hpp"

namespace slang::source {

/// Byte/character reader over either a SourceBuffer view or a std::istream.
class SourceReader {
public:
    explicit SourceReader(const SourceBuffer& buffer) noexcept;
    explicit SourceReader(std::istream& stream);

    [[nodiscard]] std::optional<char> peek(std::size_t lookahead = 0);
    std::optional<char> advance();
    [[nodiscard]] std::optional<std::string> read_line();

    [[nodiscard]] SourceLocation location() const noexcept { return loc_; }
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
