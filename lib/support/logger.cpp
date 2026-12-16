/// @file
/// @brief Implementation of slang::support::Logger and CLI log flag parsers.

#include "slang/support/logger.hpp"

#include "slang/support/format.hpp"

#include <cctype>

namespace slang::support {

namespace {

/// @brief Returns an ASCII-lowercased copy of @p sv for case-insensitive matching.
/// @param sv Input ASCII string view.
/// @return Lowercased string.
std::string ascii_lower(std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv)
        out.push_back(static_cast<char>(std::tolower(ch)));
    return out;
}

/// @brief Strips leading and trailing ASCII whitespace from @p sv.
/// @param sv Input string view.
/// @return Sub-view with surrounding whitespace removed.
std::string_view trim_ascii(std::string_view sv) noexcept
{
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front())))
        sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back())))
        sv.remove_suffix(1);
    return sv;
}

} // namespace

Logger::Logger(LoggerConfig config, std::ostream* sink) noexcept
    : config_(config), sink_(sink)
{
}

void Logger::log(LogLevel level, LogCategory category,
                 std::string_view message)
{
    if (!is_enabled(level, category))
        return;

    if (config_.timestamps) {
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
        *sink_ << '[' << us << "us]";
    }

    *sink_ << '[' << to_string(level) << "][" << to_string(category) << "] "
           << message << '\n';
}

void Logger::trace(LogCategory category, std::string_view message)
{
    log(LogLevel::Trace, category, message);
}

void Logger::debug(LogCategory category, std::string_view message)
{
    log(LogLevel::Debug, category, message);
}

void Logger::info(LogCategory category, std::string_view message)
{
    log(LogLevel::Info, category, message);
}

void Logger::warn(LogCategory category, std::string_view message)
{
    log(LogLevel::Warn, category, message);
}

void Logger::error(LogCategory category, std::string_view message)
{
    log(LogLevel::Error, category, message);
}

ScopedPhaseTimer::ScopedPhaseTimer(Logger* logger, LogCategory category,
                                   std::string_view phase_name,
                                   LogLevel level) noexcept
    : logger_(logger),
      category_(category),
      phase_name_(phase_name),
      level_(level),
      active_(logger_ != nullptr && logger_->is_enabled(level_, category_))
{
    // Skip clock acquisition completely when logging is inactive.
    if (active_) {
        start_ = std::chrono::steady_clock::now();
        logger_->log(level_, category_,
                     support::format("begin {}", phase_name_));
    }
}

ScopedPhaseTimer::~ScopedPhaseTimer()
{
    if (!active_)
        return;

    const auto elapsed_us =
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start_)
            .count();
    logger_->log(level_, category_,
                 support::format("end {} ({} us)", phase_name_, elapsed_us));
}

std::string_view to_string(LogLevel level) noexcept
{
    switch (level) {
    case LogLevel::Trace: return "trace";
    case LogLevel::Debug: return "debug";
    case LogLevel::Info: return "info";
    case LogLevel::Warn: return "warn";
    case LogLevel::Error: return "error";
    case LogLevel::Off: return "off";
    }
    return "unknown";
}

std::string_view to_string(LogCategory category) noexcept
{
    switch (category) {
    case LogCategory::None: return "none";
    case LogCategory::Driver: return "driver";
    case LogCategory::Source: return "source";
    case LogCategory::Lexer: return "lexer";
    case LogCategory::BigInt: return "bigint";
    case LogCategory::Codegen: return "codegen";
    case LogCategory::Parser: return "parser";
    case LogCategory::Sema: return "sema";
    case LogCategory::Hir: return "hir";
    case LogCategory::Module: return "module";
    case LogCategory::Runtime: return "runtime";
    case LogCategory::All: return "all";
    }
    return "mixed";
}

std::expected<LogLevel, std::string> parse_log_level(std::string_view text)
{
    const std::string lower = ascii_lower(trim_ascii(text));
    if (lower == "trace") return LogLevel::Trace;
    if (lower == "debug") return LogLevel::Debug;
    if (lower == "info") return LogLevel::Info;
    if (lower == "warn" || lower == "warning") return LogLevel::Warn;
    if (lower == "error") return LogLevel::Error;
    if (lower == "off" || lower == "none") return LogLevel::Off;
    return std::unexpected(
        support::format("invalid log level '{}'", trim_ascii(text)));
}

std::expected<LogCategory, std::string> parse_log_filter(std::string_view text)
{
    const std::string_view trimmed = trim_ascii(text);
    if (trimmed.empty())
        return std::unexpected(std::string("log filter cannot be empty"));

    LogCategory mask = LogCategory::None;
    std::size_t pos = 0;
    while (pos <= trimmed.size()) {
        const std::size_t comma = trimmed.find(',', pos);
        const std::string_view item = trim_ascii(
            comma == std::string_view::npos ? trimmed.substr(pos)
                                            : trimmed.substr(pos, comma - pos));
        const std::string lower = ascii_lower(item);

        if (lower == "all")
            mask = mask | LogCategory::All;
        else if (lower == "none")
            mask = mask | LogCategory::None;
        else if (lower == "driver")
            mask = mask | LogCategory::Driver;
        else if (lower == "source")
            mask = mask | LogCategory::Source;
        else if (lower == "lexer")
            mask = mask | LogCategory::Lexer;
        else if (lower == "bigint")
            mask = mask | LogCategory::BigInt;
        else if (lower == "codegen")
            mask = mask | LogCategory::Codegen;
        else if (lower == "parser")
            mask = mask | LogCategory::Parser;
        else if (lower == "sema")
            mask = mask | LogCategory::Sema;
        else if (lower == "hir")
            mask = mask | LogCategory::Hir;
        else if (lower == "module")
            mask = mask | LogCategory::Module;
        else if (lower == "runtime")
            mask = mask | LogCategory::Runtime;
        else
            return std::unexpected(
                support::format("unknown log category '{}'", item));

        if (comma == std::string_view::npos)
            break;
        pos = comma + 1;
    }

    return mask;
}

} // namespace slang::support
