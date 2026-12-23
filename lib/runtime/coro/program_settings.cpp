/// @file
/// @brief Settings from the environment.

#include "program_settings.hpp"

#include "../target_constants.hpp"
#include "race_view.hpp"
#include "usable_cores.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string_view>

namespace slang::rt {

namespace {

/// @brief A whole number from the environment.
std::optional<std::int64_t> number_from_environment(const char* name) {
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

SchedulerSettings read_program_settings() {
  constexpr std::int64_t kMostWorkers = std::numeric_limits<std::int32_t>::max();

  SchedulerSettings settings;
  const std::int64_t workers = number_from_environment("SLANG_WORKERS").value_or(0);
  settings.limits.cores = workers > 0
                              ? static_cast<std::uint32_t>(std::min(workers, kMostWorkers))
                              : std::max(usable_cores(), kHasRaceDetector ? kFewestWorkers : 1U);
  settings.limits.most_threads = static_cast<std::size_t>(std::max<std::int64_t>(
      number_from_environment("SLANG_MAX_THREADS").value_or(kHasSmallAddressSpace ? 1'000 : 10'000),
      0));
  if (settings.limits.most_threads > 0) // more could never run at the same time
    settings.limits.cores = static_cast<std::uint32_t>(
        std::min<std::size_t>(settings.limits.cores, settings.limits.most_threads));
  settings.limits.stack_bytes = static_cast<std::size_t>(std::max<std::int64_t>(
                                    number_from_environment("SLANG_WORKER_STACK_KB")
                                        .value_or(kHasSmallAddressSpace ? 1024 : 0),
                                    0)) *
                                1024;
  settings.has_monitor = number_from_environment("SLANG_NO_MONITOR").value_or(0) == 0;
  settings.seed =
      static_cast<std::uint64_t>(number_from_environment("SLANG_SCHED_SEED").value_or(0));
  return settings;
}

ExitWait read_exit_wait(ExitWait otherwise) {
  constexpr std::int64_t kMillisecond = 1'000'000;
  constexpr std::int64_t kMost = ExitWait::kNoLimit / kMillisecond;
  ExitWait wait = otherwise;
  if (const auto limit = number_from_environment("SLANG_EXIT_TIMEOUT_MS"))
    wait.longest_ns = *limit < 0 || *limit > kMost ? ExitWait::kNoLimit : *limit * kMillisecond;
  if (const auto report = number_from_environment("SLANG_EXIT_REPORT_MS"))
    wait.report_after_ns = std::clamp<std::int64_t>(*report, 0, kMost) * kMillisecond;
  if (const char* const detail = std::getenv("SLANG_EXIT_DETAIL")) {
    const std::string_view name = detail;
    if (name == "count")
      wait.detail = ExitDetail::Count;
    else if (name == "list")
      wait.detail = ExitDetail::List;
    else if (name == "calls")
      wait.detail = ExitDetail::Calls;
  }
  return wait;
}

} // namespace slang::rt
