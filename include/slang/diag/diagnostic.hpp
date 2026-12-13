#ifndef SLANG_DIAG_DIAGNOSTIC_HPP
#define SLANG_DIAG_DIAGNOSTIC_HPP

#include <cstddef>
#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "slang/source/source_buffer.hpp"

namespace slang::diag {

/// Diagnostic severity level.
enum class DiagnosticSeverity : std::uint8_t {
    Note,
    Warning,
    Error,
};

/// Structured compiler diagnostic anchored to a source span.
struct Diagnostic {
    DiagnosticSeverity severity = DiagnosticSeverity::Error;
    std::string code;
    std::string message;
    source::SourceSpan span;
    std::string hint;
};

/// Accumulates compiler diagnostics without emitting directly to stdout/stderr.
class DiagnosticEngine {
public:
    explicit DiagnosticEngine(std::size_t max_errors = 0) noexcept;

    void report(Diagnostic diag);
    void report_error(std::string code, std::string message,
                      source::SourceSpan span, std::string hint = {});
    void report_warning(std::string code, std::string message,
                        source::SourceSpan span, std::string hint = {});

    [[nodiscard]] bool has_errors() const noexcept
    {
        return error_count_ > 0;
    }
    [[nodiscard]] std::size_t error_count() const noexcept
    {
        return error_count_;
    }
    [[nodiscard]] std::size_t warning_count() const noexcept
    {
        return warning_count_;
    }
    [[nodiscard]] const std::vector<Diagnostic>& diagnostics() const noexcept
    {
        return diagnostics_;
    }

    void clear() noexcept;

private:
    std::size_t max_errors_;
    std::size_t error_count_ = 0;
    std::size_t warning_count_ = 0;
    std::vector<Diagnostic> diagnostics_;
};

[[nodiscard]] std::string_view to_string(DiagnosticSeverity severity) noexcept;

/// Renders a diagnostic with source line numbers, surrounding context, and ^~~~ carets.
void render_diagnostic(const Diagnostic& diag,
                       const source::SourceBuffer& source, std::ostream& out,
                       std::size_t context_lines = 1);

} // namespace slang::diag

#endif // SLANG_DIAG_DIAGNOSTIC_HPP
