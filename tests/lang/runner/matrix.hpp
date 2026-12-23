/// @file
/// @brief The matrix of a language test: the settings of the coroutine scheduler, and the
///        optimisation levels, with which a program runs.
///
/// A program that uses coroutines must behave the same with any number of workers, with the monitor
/// on and off, and at every level. A line `//@ matrix: workers=1,4 monitor=on,off` runs it once
/// with each combination.

#ifndef SLANG_TESTS_LANG_RUNNER_MATRIX_HPP
#define SLANG_TESTS_LANG_RUNNER_MATRIX_HPP

#include <compare>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace slang::lang_test {

/// @brief How one run of a program is set up. What is empty is left to the runtime, whatever the
///        environment of the runner says.
struct Setting {
  std::optional<int> workers = {};  ///< `SLANG_WORKERS`.
  std::optional<bool> monitor = {}; ///< `false` sets `SLANG_NO_MONITOR`.
  std::optional<int> seed = {};     ///< `SLANG_SCHED_SEED`.
  int level = 0;                    ///< The program is built with `-O<level>`.

  /// @brief Orders settings, to find the ones that are listed twice.
  auto operator<=>(const Setting&) const = default;
};

/// @brief Reads the value of a `//@ matrix:` line.
/// @param parts Words such as `workers=1,2,4`; the keys are `workers`, `monitor`
///              (`on`, `off`), `seed`, and `level` (0 to 3; `0,3` without it).
/// @param matrix Receives every combination of the values that is not in it yet.
/// @return Nothing, or what is wrong with the line.
[[nodiscard]] std::expected<void, std::string> add_matrix_line(std::span<const std::string> parts,
                                                               std::vector<Setting>& matrix);

/// @brief Names a setting as a `matrix` line does, without the level.
/// @param setting Setting to name.
/// @return For example `workers=2 monitor=off`; empty when nothing is set.
[[nodiscard]] std::string describe(const Setting& setting);

/// @brief Returns the environment variables that make a setting.
/// @param setting Setting to use.
/// @return Changes for support::ProcessRequest::environment.
[[nodiscard]] std::vector<std::string> environment(const Setting& setting);

} // namespace slang::lang_test

#endif // SLANG_TESTS_LANG_RUNNER_MATRIX_HPP
