/// @file
/// @brief Unique temporary directory paths for tests (date, PID, and counter).

#ifndef SLANG_TESTS_SUPPORT_TEMP_DIR_HPP
#define SLANG_TESTS_SUPPORT_TEMP_DIR_HPP

#include <atomic>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <unistd.h>

namespace slang::test_support {

/// @brief Returns a unique directory path under the system temporary directory.
///
/// Includes the UTC date/time, process id, and a monotonic counter so parallel
/// test processes never collide on fixed `/tmp/...` names.
/// @param prefix Short descriptive prefix for the directory name.
/// @return Path to a fresh temporary directory (not yet created on disk).
inline std::filesystem::path unique_temp_dir(std::string_view prefix)
{
    static std::atomic<std::uint64_t> counter{0};
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    gmtime_r(&tt, &utc);
    const std::uint64_t seq = counter.fetch_add(1, std::memory_order_relaxed);
    std::error_code ec;
    const auto base = std::filesystem::temp_directory_path(ec);
    return base / std::format("{}_{:04d}{:02d}{:02d}_{:02d}{:02d}{:02d}_{}_{}",
                              prefix, utc.tm_year + 1900, utc.tm_mon + 1,
                              utc.tm_mday, utc.tm_hour, utc.tm_min, utc.tm_sec,
                              static_cast<long>(::getpid()), seq);
}

} // namespace slang::test_support

#endif // SLANG_TESTS_SUPPORT_TEMP_DIR_HPP
