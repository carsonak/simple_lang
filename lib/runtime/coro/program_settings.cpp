/// @file
/// @brief Settings from the environment, and how many cores the process may use.

#include "program_settings.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <string>
#include <unistd.h>

#if defined(__linux__)
#include <sched.h>
#endif

namespace slang::rt {

namespace {

/// @brief A whole number from the environment.
std::optional<std::int64_t> number_from_environment(const char* name)
{
    const char* const text = std::getenv(name);
    if (text == nullptr || *text == '\0')
        return std::nullopt;
    char* end = nullptr;
    const long long value = std::strtoll(text, &end, 10);
    if (end == text)
        return std::nullopt;
    return value;
}

/// @brief Cores that a control group pays for, rounded up: `docker run --cpus`.
std::optional<std::uint32_t> cores_of_control_group()
{
    std::string quota;
    double period = 0;
    if (std::ifstream version_2("/sys/fs/cgroup/cpu.max"); version_2) {
        version_2 >> quota >> period;
    } else {
        std::ifstream("/sys/fs/cgroup/cpu/cpu.cfs_quota_us") >> quota;
        std::ifstream("/sys/fs/cgroup/cpu/cpu.cfs_period_us") >> period;
    }
    const double microseconds = std::strtod(quota.c_str(), nullptr); // "max" gives 0
    if (microseconds <= 0 || period <= 0)
        return std::nullopt;
    return static_cast<std::uint32_t>((microseconds + period - 1) / period);
}

std::uint32_t usable_cores()
{
    auto cores = static_cast<std::uint32_t>(std::max(::sysconf(_SC_NPROCESSORS_ONLN), 1L));
#if defined(__linux__)
    cpu_set_t allowed;
    CPU_ZERO(&allowed);
    if (::sched_getaffinity(0, sizeof(allowed), &allowed) == 0)
        cores = static_cast<std::uint32_t>(CPU_COUNT(&allowed));
#endif
    if (const auto paid = cores_of_control_group())
        cores = std::min(cores, *paid);
    return std::max(cores, 1U);
}

} // namespace

SchedulerSettings read_program_settings()
{
    constexpr bool kSmallAddressSpace = sizeof(void*) == 4;
    constexpr std::int64_t kMostWorkers = 1024;

    SchedulerSettings settings;
    const auto workers = number_from_environment("SLANG_WORKERS");
    settings.limits.cores =
        workers.value_or(0) > 0
            ? static_cast<std::uint32_t>(std::min(*workers, kMostWorkers))
            : usable_cores();
    settings.limits.most_threads = static_cast<std::size_t>(std::max<std::int64_t>(
        number_from_environment("SLANG_MAX_THREADS")
            .value_or(kSmallAddressSpace ? 1'000 : 10'000),
        0));
    if (settings.limits.most_threads > 0) // more could never run at the same time
        settings.limits.cores = static_cast<std::uint32_t>(std::min<std::size_t>(
            settings.limits.cores, settings.limits.most_threads));
    settings.limits.stack_bytes =
        static_cast<std::size_t>(std::max<std::int64_t>(
            number_from_environment("SLANG_WORKER_STACK_KB")
                .value_or(kSmallAddressSpace ? 1024 : 0),
            0)) *
        1024;
    settings.has_monitor = number_from_environment("SLANG_NO_MONITOR").value_or(0) == 0;
    settings.seed = static_cast<std::uint64_t>(
        number_from_environment("SLANG_SCHED_SEED").value_or(0));
    return settings;
}

} // namespace slang::rt
