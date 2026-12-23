/// @file
/// @brief How many workers a program gets, also on machines larger than those we have.

#include "coro/program_settings.hpp"
#include "coro/usable_cores.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace slang::rt::test {
namespace {

/// @brief Sets a variable of the environment until the end of the scope.
class ScopedVariable {
public:
  ScopedVariable(const char* name, const std::string& value) : name_(name) {
    if (const char* const before = std::getenv(name))
      before_ = before;
    ::setenv(name, value.c_str(), 1);
  }

  ~ScopedVariable() {
    if (before_.empty())
      ::unsetenv(name_);
    else
      ::setenv(name_, before_.c_str(), 1);
  }

  ScopedVariable(const ScopedVariable&) = delete;
  ScopedVariable& operator=(const ScopedVariable&) = delete;

private:
  const char* name_;
  std::string before_;
};

} // namespace

TEST_CASE("The number of workers is what was asked for", "[coro][settings]") {
  const ScopedVariable threads("SLANG_MAX_THREADS", "1000000");
  for (const std::uint32_t workers : {1U, 4U, 1024U, 2000U, 100000U}) {
    const ScopedVariable variable("SLANG_WORKERS", std::to_string(workers));
    CHECK(read_program_settings().limits.cores == workers);
  }
  const ScopedVariable none("SLANG_WORKERS", "0");
  CHECK(read_program_settings().limits.cores >= 1);
}

#if defined(__linux__)
TEST_CASE("Allowed cores are counted on a machine of any size", "[coro][settings]") {
  // 2,000 cores, of which the process may use every second one.
  const auto large_machine = [](pid_t, std::size_t bytes, cpu_set_t* allowed) {
    constexpr int kCores = 2000;
    if (bytes * 8 < kCores) {
      errno = EINVAL;
      return -1;
    }
    for (int core = 0; core < kCores; core += 2)
      CPU_SET_S(static_cast<std::size_t>(core), bytes, allowed);
    return 0;
  };
  CHECK(count_allowed_cores(large_machine) == 1000U);

  const auto refused = [](pid_t, std::size_t, cpu_set_t*) {
    errno = EPERM;
    return -1;
  };
  CHECK_FALSE(count_allowed_cores(refused).has_value());
  const auto never_large_enough = [](pid_t, std::size_t, cpu_set_t*) {
    errno = EINVAL;
    return -1;
  };
  CHECK_FALSE(count_allowed_cores(never_large_enough).has_value());
  CHECK(count_allowed_cores(::sched_getaffinity).value_or(0) >= 1U);
}
#endif

} // namespace slang::rt::test
