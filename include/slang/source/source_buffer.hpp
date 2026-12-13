#ifndef SLANG_SOURCE_SOURCE_BUFFER_HPP
#define SLANG_SOURCE_SOURCE_BUFFER_HPP

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace slang::source {

/// 1-based line and column paired with a 0-based byte offset.
struct SourceLocation {
    std::size_t line = 1;
    std::size_t column = 1;
    std::size_t offset = 0;

    friend bool operator==(const SourceLocation&,
                           const SourceLocation&) = default;
};

/// Half-open byte span anchored at a starting SourceLocation.
struct SourceSpan {
    SourceLocation start;
    std::size_t length = 1;

    friend bool operator==(const SourceSpan&, const SourceSpan&) = default;
};

/// Immutable named source buffer with precomputed O(1) line lookup.
class SourceBuffer {
public:
    SourceBuffer(std::string name, std::string content);

    [[nodiscard]] std::string_view name() const noexcept { return name_; }
    [[nodiscard]] std::string_view content() const noexcept
    {
        return content_;
    }
    [[nodiscard]] std::size_t size() const noexcept { return content_.size(); }
    [[nodiscard]] bool empty() const noexcept { return content_.empty(); }
    [[nodiscard]] std::size_t line_count() const noexcept
    {
        return line_starts_.size();
    }

    [[nodiscard]] std::string_view
    line_text(std::size_t one_based_line) const noexcept;

    [[nodiscard]] SourceLocation
    location_for_offset(std::size_t offset) const noexcept;

private:
    std::string name_;
    std::string content_;
    std::vector<std::size_t> line_starts_;
};

} // namespace slang::source

#endif // SLANG_SOURCE_SOURCE_BUFFER_HPP
