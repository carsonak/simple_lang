/// @file
/// @brief Implementation of slang::diag::DiagnosticEngine and caret snippet renderer.

#include "slang/diag/diagnostic.hpp"

#include <algorithm>
#include <iomanip>

namespace slang::diag {

namespace {

/// @brief Counts the base-10 digits needed to display line number @p n.
/// @param n Non-negative line number.
/// @return Minimum gutter width in characters (at least 1).
std::size_t digit_count(std::size_t n) noexcept
{
    std::size_t width = 1;
    while (n >= 10) {
        n /= 10;
        ++width;
    }
    return width;
}

} // namespace

DiagnosticEngine::DiagnosticEngine(std::size_t max_errors) noexcept
    : max_errors_(max_errors)
{
}

void DiagnosticEngine::report(Diagnostic diag)
{
    if (diag.severity == DiagnosticSeverity::Error) {
        if (max_errors_ > 0 && error_count_ >= max_errors_)
            return;
        ++error_count_;
    } else if (diag.severity == DiagnosticSeverity::Warning) {
        ++warning_count_;
    }
    diagnostics_.push_back(std::move(diag));
}

void DiagnosticEngine::report_error(std::string code, std::string message,
                                    source::SourceSpan span, std::string hint)
{
    report(Diagnostic{
        .severity = DiagnosticSeverity::Error,
        .code = std::move(code),
        .message = std::move(message),
        .span = span,
        .hint = std::move(hint),
    });
}

void DiagnosticEngine::report_warning(std::string code, std::string message,
                                      source::SourceSpan span,
                                      std::string hint)
{
    report(Diagnostic{
        .severity = DiagnosticSeverity::Warning,
        .code = std::move(code),
        .message = std::move(message),
        .span = span,
        .hint = std::move(hint),
    });
}

void DiagnosticEngine::clear() noexcept
{
    diagnostics_.clear();
    error_count_ = 0;
    warning_count_ = 0;
}

std::string_view to_string(DiagnosticSeverity severity) noexcept
{
    switch (severity) {
    case DiagnosticSeverity::Note: return "note";
    case DiagnosticSeverity::Warning: return "warning";
    case DiagnosticSeverity::Error: return "error";
    }
    return "error";
}

void render_diagnostic(const Diagnostic& diag,
                       const source::SourceBuffer& source, std::ostream& out,
                       std::size_t context_lines)
{
    out << to_string(diag.severity);
    if (!diag.code.empty())
        out << '[' << diag.code << ']';
    out << ": " << diag.message << '\n';

    const std::size_t target_line =
        std::clamp<std::size_t>(diag.span.start.line, 1,
                                std::max<std::size_t>(source.line_count(), 1));
    const std::size_t target_col = std::max<std::size_t>(diag.span.start.column, 1);

    const std::size_t first_line =
        target_line > context_lines ? target_line - context_lines : 1;
    const std::size_t last_line =
        std::min(source.line_count(), target_line + context_lines);
    const std::size_t gutter_width = digit_count(last_line);
    const std::string blank_gutter(gutter_width, ' ');

    out << ' ' << blank_gutter << "--> " << source.name() << ':' << target_line
        << ':' << target_col << '\n';
    out << ' ' << blank_gutter << " |\n";

    for (std::size_t line = first_line; line <= last_line; ++line) {
        const std::string_view text = source.line_text(line);
        out << ' ' << std::setw(static_cast<int>(gutter_width)) << line
            << " | " << text << '\n';

        if (line == target_line) {
            out << ' ' << blank_gutter << " | ";
            const std::size_t prefix_len = target_col - 1;
            // Preserve literal tabs before the caret so alignment matches the
            // terminal's tab stops on the source line above.
            for (std::size_t i = 0; i < prefix_len; ++i) {
                const char ch = (i < text.size() && text[i] == '\t') ? '\t' : ' ';
                out << ch;
            }

            // Clamp highlight width to the remainder of the current line.
            const std::size_t avail =
                prefix_len < text.size() ? (text.size() - prefix_len) : 1;
            const std::size_t caret_len =
                std::clamp<std::size_t>(diag.span.length, 1,
                                        std::max<std::size_t>(avail, 1));
            out << '^';
            for (std::size_t i = 1; i < caret_len; ++i)
                out << '~';
            out << '\n';
        }
    }

    if (!diag.hint.empty()) {
        out << ' ' << blank_gutter << " |\n";
        out << ' ' << blank_gutter << " = hint: " << diag.hint << '\n';
    }
}

} // namespace slang::diag
