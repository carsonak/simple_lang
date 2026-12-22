/// @file
/// @brief Asks the system how many cores there are for this process.

#include "usable_cores.hpp"

#include <algorithm>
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

} // namespace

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

} // namespace slang::rt
