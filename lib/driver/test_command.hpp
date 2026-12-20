/// @file
/// @brief Parts of `slangc test`: finding tests, and running them.

#ifndef SLANG_LIB_DRIVER_TEST_COMMAND_HPP
#define SLANG_LIB_DRIVER_TEST_COMMAND_HPP

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <ostream>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "slang/module/module_graph.hpp"

namespace slang::driver {

/// @brief A module with test files.
struct TestModule {
    std::string name;                ///< Name under which others import it.
    std::filesystem::path directory; ///< Where its files are.
};

/// @brief What the arguments of `slangc test` name.
struct TestSelection {
    std::vector<TestModule> modules; ///< Modules to compile with their tests.
    /// Test files whose tests run; empty for all files of the modules.
    std::set<std::filesystem::path> files;
};

/// @brief Finds the modules that have test files.
///
/// Directories are searched with everything below them, except for hidden
/// directories and other projects, which have a `slang.toml` of their own.
/// @param paths Directories and test files.
/// @param cfg Search roots, which give the modules their names.
/// @return The modules, or which path is not usable.
[[nodiscard]] std::expected<TestSelection, std::string>
find_test_modules(std::span<const std::string> paths,
                  const module::ModuleSearchConfig& cfg);

/// @brief One function marked `@[test]`.
struct TestCase {
    std::string name;                ///< Full name of the function.
    std::filesystem::path file;      ///< File that it stands in.
    std::size_t line = 0;            ///< Line of its declaration.
    std::string traps;               ///< Code it must stop with, or empty.
};

/// @brief How tests run.
struct TestLimits {
    std::chrono::seconds timeout{10}; ///< Longest time of one test; 0 for no limit.
    bool fail_fast = false;           ///< Whether the first failure ends all tests.
    std::size_t jobs = 0;             ///< Concurrent test workers; 0 for all cores.
};

/// @brief Runs each test in a process of its own, several at a time.
///
/// A test runs in the directory of its file, so that it finds files it needs. It
/// can make a directory of its own beside @p exe, which is removed after it.
/// @param exe Executable whose first argument is the index of a test.
/// @param tests Tests, in the order of their index.
/// @param limits When to stop them.
/// @param out Receives the failures and a summary.
/// @return `0` when every test passed, otherwise `1`.
[[nodiscard]] int run_test_cases(const std::filesystem::path& exe,
                                 std::span<const TestCase> tests,
                                 TestLimits limits,
                                 std::ostream& out);

} // namespace slang::driver

#endif // SLANG_LIB_DRIVER_TEST_COMMAND_HPP
