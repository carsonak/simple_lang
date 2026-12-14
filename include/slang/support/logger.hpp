/// @file
/// @brief Dependency-injected structured logger and phase-timing helpers.

#ifndef SLANG_SUPPORT_LOGGER_HPP
#define SLANG_SUPPORT_LOGGER_HPP

#include <chrono>
#include <cstdint>
#include <expected>
#include <iostream>
#include <ostream>
#include <string>
#include <string_view>

/// @brief Root namespace for the `simple_lang` compiler and runtime libraries.
namespace slang {
/// @brief Low-level support utilities shared across compiler subsystems.
namespace support {

/// @brief Verbosity thresholds for compiler event and phase logging.
enum class LogLevel : std::uint8_t {
    Trace = 0, ///< Per-token and fine-grained internal trace events.
    Debug = 1, ///< Phase transitions, timings, and detailed state summaries.
    Info = 2,  ///< High-level compilation milestones.
    Warn = 3,  ///< Recoverable anomalies or non-fatal warnings.
    Error = 4, ///< Fatal or compilation-halting errors.
    Off = 5,   ///< Disables all log output.
};

/// @brief Subsystem bitmask used to filter log output by compiler stage.
enum class LogCategory : std::uint16_t {
    None = 0,          ///< Matches no compiler subsystem.
    Driver = 1U << 0,  ///< CLI driver and session orchestration.
    Source = 1U << 1,  ///< Source buffers and character readers.
    Lexer = 1U << 2,   ///< Lexical analysis and token scanning.
    BigInt = 1U << 3,  ///< Arbitrary-precision arithmetic operations.
    Codegen = 1U << 4, ///< LLVM IR generation and verification.
    Parser = 1U << 5,  ///< Syntactic parsing and AST construction.
    Sema = 1U << 6,    ///< Name resolution, type checking, and ownership analysis.
    Hir = 1U << 7,     ///< High-level typed IR lowering and serialization.
    Module = 1U << 8,  ///< Manifest, module graph, and `.slmod` caches.
    Runtime = 1U << 9, ///< Runtime regions, coroutines, channels, and formatting.
    All = 0xFFFFU,     ///< Matches every compiler subsystem.
};

/// @brief Combines two log category bitmasks with bitwise OR.
/// @param lhs First category mask.
/// @param rhs Second category mask.
/// @return Combined category mask.
constexpr LogCategory operator|(LogCategory lhs, LogCategory rhs) noexcept
{
    return static_cast<LogCategory>(static_cast<std::uint16_t>(lhs) |
                                    static_cast<std::uint16_t>(rhs));
}

/// @brief Intersects two log category bitmasks with bitwise AND.
/// @param lhs First category mask.
/// @param rhs Second category mask.
/// @return Intersected category mask.
constexpr LogCategory operator&(LogCategory lhs, LogCategory rhs) noexcept
{
    return static_cast<LogCategory>(static_cast<std::uint16_t>(lhs) &
                                    static_cast<std::uint16_t>(rhs));
}

/// @brief Tests whether a category mask includes any bits from @p item.
/// @param mask Active filter bitmask.
/// @param item Category bit(s) to check.
/// @return `true` if @p mask enables @p item, otherwise `false`.
constexpr bool has_category(LogCategory mask, LogCategory item) noexcept
{
    return (static_cast<std::uint16_t>(mask) &
            static_cast<std::uint16_t>(item)) != 0;
}

/// @brief Configuration for a dependency-injected Logger instance.
struct LoggerConfig {
    LogLevel level = LogLevel::Off;          ///< Minimum severity emitted.
    LogCategory categories = LogCategory::All; ///< Enabled subsystem bitmask.
    bool timestamps = false;                 ///< Prepends steady-clock microsecond timestamps when true.
};

/// @brief Dependency-injected structured logger with zero global mutable state.
class Logger {
public:
    /// @brief Constructs a logger writing formatted events to @p sink.
    /// @param config Initial severity threshold, category mask, and timestamp setting.
    /// @param sink Output stream receiving log lines; `nullptr` silences all output.
    explicit Logger(LoggerConfig config = {},
                    std::ostream* sink = &std::clog) noexcept;

    /// @brief Checks whether a message at @p level and @p category would be emitted.
    /// @param level Severity of the candidate message.
    /// @param category Subsystem emitting the candidate message.
    /// @return `true` if logging is enabled for this level and category.
    [[nodiscard]] bool is_enabled(LogLevel level,
                                  LogCategory category) const noexcept
    {
        return sink_ != nullptr && config_.level != LogLevel::Off &&
               static_cast<std::uint8_t>(level) >=
                   static_cast<std::uint8_t>(config_.level) &&
               has_category(config_.categories, category);
    }

    /// @brief Returns the active logger configuration.
    /// @return Immutable reference to the current LoggerConfig.
    [[nodiscard]] const LoggerConfig& config() const noexcept
    {
        return config_;
    }

    /// @brief Replaces the active logger configuration.
    /// @param config New logger configuration.
    void set_config(LoggerConfig config) noexcept { config_ = config; }

    /// @brief Redirects log output to a different stream.
    /// @param sink Output stream pointer, or `nullptr` to disable emission.
    void set_sink(std::ostream* sink) noexcept { sink_ = sink; }

    /// @brief Emits a formatted log entry if @p level and @p category are enabled.
    /// @param level Message severity.
    /// @param category Originating compiler subsystem.
    /// @param message Pre-formatted message text.
    void log(LogLevel level, LogCategory category, std::string_view message);

    /// @brief Lazily formats and logs a message only when enabled.
    /// @tparam MessageFn Nullary callable returning a string-like message.
    /// @param level Message severity.
    /// @param category Originating compiler subsystem.
    /// @param fn Callable invoked only if is_enabled(level, category) is true.
    template <typename MessageFn>
    void log_lazy(LogLevel level, LogCategory category, MessageFn&& fn)
    {
        if (is_enabled(level, category))
            log(level, category, fn());
    }

    /// @brief Logs a message at LogLevel::Trace.
    /// @param category Originating compiler subsystem.
    /// @param message Message text.
    void trace(LogCategory category, std::string_view message);

    /// @brief Logs a message at LogLevel::Debug.
    /// @param category Originating compiler subsystem.
    /// @param message Message text.
    void debug(LogCategory category, std::string_view message);

    /// @brief Logs a message at LogLevel::Info.
    /// @param category Originating compiler subsystem.
    /// @param message Message text.
    void info(LogCategory category, std::string_view message);

    /// @brief Logs a message at LogLevel::Warn.
    /// @param category Originating compiler subsystem.
    /// @param message Message text.
    void warn(LogCategory category, std::string_view message);

    /// @brief Logs a message at LogLevel::Error.
    /// @param category Originating compiler subsystem.
    /// @param message Message text.
    void error(LogCategory category, std::string_view message);

private:
    LoggerConfig config_;
    std::ostream* sink_;
};

/// @brief RAII microsecond timer emitting begin/end phase logs when enabled.
/// @note Avoids querying `steady_clock` when logging is disabled.
class ScopedPhaseTimer {
public:
    /// @brief Starts timing @p phase_name if @p logger enables @p level and @p category.
    /// @param logger Optional logger pointer (`nullptr` disables timing).
    /// @param category Subsystem category for the phase log.
    /// @param phase_name Human-readable phase label (must outlive the timer).
    /// @param level Severity used for begin/end messages.
    ScopedPhaseTimer(Logger* logger, LogCategory category,
                     std::string_view phase_name,
                     LogLevel level = LogLevel::Debug) noexcept;

    /// @brief Emits the elapsed duration in microseconds if timing was active.
    ~ScopedPhaseTimer();

    ScopedPhaseTimer(const ScopedPhaseTimer&) = delete;
    ScopedPhaseTimer& operator=(const ScopedPhaseTimer&) = delete;

private:
    Logger* logger_;
    LogCategory category_;
    std::string_view phase_name_;
    LogLevel level_;
    bool active_;
    std::chrono::steady_clock::time_point start_;
};

/// @brief Converts a LogLevel to its lowercase display name.
/// @param level Log level to format.
/// @return Static string view naming @p level.
[[nodiscard]] std::string_view to_string(LogLevel level) noexcept;

/// @brief Converts a single LogCategory to its lowercase display name.
/// @param category Log category to format.
/// @return Static string view naming @p category.
[[nodiscard]] std::string_view to_string(LogCategory category) noexcept;

/// @brief Parses a CLI log-level name (case-insensitive).
/// @param text Input level string (e.g., `"debug"`, `"off"`).
/// @return Parsed LogLevel on success, or an error description.
[[nodiscard]] std::expected<LogLevel, std::string>
parse_log_level(std::string_view text);

/// @brief Parses a comma-separated CLI category filter list.
/// @param text Comma-separated category names (e.g., `"driver,lexer"`).
/// @return Combined LogCategory bitmask on success, or an error description.
[[nodiscard]] std::expected<LogCategory, std::string>
parse_log_filter(std::string_view text);

} // namespace support
} // namespace slang

#endif // SLANG_SUPPORT_LOGGER_HPP
