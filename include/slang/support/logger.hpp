#ifndef SLANG_SUPPORT_LOGGER_HPP
#define SLANG_SUPPORT_LOGGER_HPP

#include <chrono>
#include <cstdint>
#include <expected>
#include <iostream>
#include <ostream>
#include <string>
#include <string_view>

namespace slang::support {

/// Verbosity thresholds for compiler event and phase logging.
enum class LogLevel : std::uint8_t {
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Off = 5,
};

/// Subsystem bitmask used to filter log output by compiler stage.
enum class LogCategory : std::uint16_t {
    None = 0,
    Driver = 1U << 0,
    Source = 1U << 1,
    Lexer = 1U << 2,
    BigInt = 1U << 3,
    Codegen = 1U << 4,
    All = 0xFFFFU,
};

constexpr LogCategory operator|(LogCategory lhs, LogCategory rhs) noexcept
{
    return static_cast<LogCategory>(static_cast<std::uint16_t>(lhs) |
                                    static_cast<std::uint16_t>(rhs));
}

constexpr LogCategory operator&(LogCategory lhs, LogCategory rhs) noexcept
{
    return static_cast<LogCategory>(static_cast<std::uint16_t>(lhs) &
                                    static_cast<std::uint16_t>(rhs));
}

constexpr bool has_category(LogCategory mask, LogCategory item) noexcept
{
    return (static_cast<std::uint16_t>(mask) &
            static_cast<std::uint16_t>(item)) != 0;
}

/// Configuration for a dependency-injected Logger instance.
struct LoggerConfig {
    LogLevel level = LogLevel::Off;
    LogCategory categories = LogCategory::All;
    bool timestamps = false;
};

/// Dependency-injected structured logger with zero global mutable state.
class Logger {
public:
    explicit Logger(LoggerConfig config = {},
                    std::ostream* sink = &std::clog) noexcept;

    [[nodiscard]] bool is_enabled(LogLevel level,
                                  LogCategory category) const noexcept
    {
        return sink_ != nullptr && config_.level != LogLevel::Off &&
               static_cast<std::uint8_t>(level) >=
                   static_cast<std::uint8_t>(config_.level) &&
               has_category(config_.categories, category);
    }

    [[nodiscard]] const LoggerConfig& config() const noexcept
    {
        return config_;
    }

    void set_config(LoggerConfig config) noexcept { config_ = config; }
    void set_sink(std::ostream* sink) noexcept { sink_ = sink; }

    void log(LogLevel level, LogCategory category, std::string_view message);

    template <typename MessageFn>
    void log_lazy(LogLevel level, LogCategory category, MessageFn&& fn)
    {
        if (is_enabled(level, category))
            log(level, category, fn());
    }

    void trace(LogCategory category, std::string_view message);
    void debug(LogCategory category, std::string_view message);
    void info(LogCategory category, std::string_view message);
    void warn(LogCategory category, std::string_view message);
    void error(LogCategory category, std::string_view message);

private:
    LoggerConfig config_;
    std::ostream* sink_;
};

/// RAII microsecond timer emitting start/end phase logs when enabled.
class ScopedPhaseTimer {
public:
    ScopedPhaseTimer(Logger* logger, LogCategory category,
                     std::string_view phase_name,
                     LogLevel level = LogLevel::Debug) noexcept;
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

[[nodiscard]] std::string_view to_string(LogLevel level) noexcept;
[[nodiscard]] std::string_view to_string(LogCategory category) noexcept;
[[nodiscard]] std::expected<LogLevel, std::string>
parse_log_level(std::string_view text);
[[nodiscard]] std::expected<LogCategory, std::string>
parse_log_filter(std::string_view text);

} // namespace slang::support

#endif // SLANG_SUPPORT_LOGGER_HPP
