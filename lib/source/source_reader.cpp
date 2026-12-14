/// @file
/// @brief Implementation of slang::source::SourceReader.

#include "slang/source/source_reader.hpp"

#include <utility>

namespace slang::source {

SourceReader::SourceReader(const SourceBuffer& buffer) noexcept
    : view_(buffer.content()), stream_eof_(true)
{
    loc_.file = buffer.file_id();
}

SourceReader::SourceReader(std::istream& stream) : stream_(&stream) {}

bool SourceReader::ensure_buffered(std::size_t needed)
{
    if (stream_ == nullptr)
        return pos_ + needed < view_.size();

    while (pos_ + needed >= stream_buf_.size() && !stream_eof_) {
        const int ch = stream_->get();
        if (ch == std::istream::traits_type::eof()) {
            stream_eof_ = true;
            break;
        }
        stream_buf_.push_back(
            static_cast<char>(std::istream::traits_type::to_char_type(ch)));
    }

    return pos_ + needed < stream_buf_.size();
}

std::optional<char> SourceReader::peek(std::size_t lookahead)
{
    if (!ensure_buffered(lookahead))
        return std::nullopt;

    if (stream_ == nullptr)
        return view_[pos_ + lookahead];
    return stream_buf_[pos_ + lookahead];
}

std::optional<char> SourceReader::advance()
{
    auto ch = peek(0);
    if (!ch.has_value())
        return std::nullopt;

    ++pos_;
    ++loc_.offset;
    if (*ch == '\n') {
        ++loc_.line;
        loc_.column = 1;
    } else {
        ++loc_.column;
    }

    // Periodically compact the consumed prefix in stream mode to bound memory
    // while keeping amortized O(1) per-byte cost.
    if (stream_ != nullptr && pos_ >= 4096) {
        stream_buf_.erase(0, pos_);
        pos_ = 0;
    }

    return ch;
}

std::optional<std::string> SourceReader::read_line()
{
    if (eof())
        return std::nullopt;

    std::string line;
    while (auto ch = advance()) {
        if (*ch == '\n') {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            break;
        }
        line.push_back(*ch);
    }
    return line;
}

bool SourceReader::eof() noexcept { return !peek(0).has_value(); }

} // namespace slang::source
