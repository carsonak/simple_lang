/// @file
/// @brief Settings from the environment.

#include "program_settings.hpp"

#include "usable_cores.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>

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
