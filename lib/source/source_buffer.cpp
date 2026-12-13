#include "slang/source/source_buffer.hpp"

#include <algorithm>

namespace slang::source {

SourceBuffer::SourceBuffer(std::string name, std::string content)
    : name_(std::move(name)), content_(std::move(content))
{
    line_starts_.push_back(0);
    for (std::size_t i = 0; i < content_.size(); ++i) {
        if (content_[i] == '\n')
            line_starts_.push_back(i + 1);
    }
}

std::string_view
SourceBuffer::line_text(std::size_t one_based_line) const noexcept
{
    if (one_based_line == 0 || one_based_line > line_starts_.size())
        return {};

    const std::size_t start = line_starts_[one_based_line - 1];
    std::size_t end = (one_based_line < line_starts_.size())
                          ? line_starts_[one_based_line]
                          : content_.size();

    if (end > start && content_[end - 1] == '\n')
        --end;
    if (end > start && content_[end - 1] == '\r')
        --end;

    return std::string_view(content_).substr(start, end - start);
}

SourceLocation
SourceBuffer::location_for_offset(std::size_t offset) const noexcept
{
    const std::size_t clamped = std::min(offset, content_.size());
    const auto it = std::upper_bound(line_starts_.begin(), line_starts_.end(),
                                     clamped);
    const std::size_t line_idx =
        static_cast<std::size_t>((it - line_starts_.begin()) - 1);
    const std::size_t line_start = line_starts_[line_idx];
    return SourceLocation{
        .line = line_idx + 1,
        .column = (clamped - line_start) + 1,
        .offset = clamped,
    };
}

} // namespace slang::source
