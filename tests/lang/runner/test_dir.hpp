/// @file
/// @brief A directory in which the tests of the runner write language tests.

#ifndef SLANG_TESTS_LANG_RUNNER_TEST_DIR_HPP
#define SLANG_TESTS_LANG_RUNNER_TEST_DIR_HPP

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include "../../support/temp_dir.hpp"
#include "lang_test.hpp"

namespace slang::lang_test {

/// @brief A directory of test files that is removed with its scope.
class TestDir {
public:
    /// @brief Makes the directory.
    /// @param name Unique name.
    explicit TestDir(std::string_view name)
        : path_(slang::test_support::unique_temp_dir(name))
    {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_);
    }
    TestDir(const TestDir&) = delete;
    TestDir& operator=(const TestDir&) = delete;
    ~TestDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }

    /// @brief Writes a file.
    /// @param name Name relative to the directory.
    /// @param text Its content.
    /// @return Its path.
    std::filesystem::path write(std::string_view name, std::string_view text) const
    {
        const std::filesystem::path file = path_ / name;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
        return file;
    }

    /// @brief Writes a test and runs it.
    /// @param name Name that says what it must show.
    /// @param text The program.
    /// @param bless Rewrite the expected output.
    /// @return The report, joined to one text; empty when the test passed.
    std::string run(std::string_view name, std::string_view text,
                    bool bless = false) const
    {
        return run_at(write(name, text), bless);
    }

    /// @brief Runs a test that has been written.
    /// @param path The test.
    /// @param bless Rewrite the expected output.
    /// @return As above.
    static std::string run_at(const std::filesystem::path& path, bool bless = false)
    {
        return run_at(path, Tools{.bless = bless});
    }

    /// @brief Runs a test that has been written.
    /// @param path The test.
    /// @param tools Settings; programs that it does not name are filled in.
    /// @return As above.
    static std::string run_at(const std::filesystem::path& path, Tools tools)
    {
        const auto test = read_test(path);
        if (!test)
            return "problem: " + test.error();
        if (tools.slangc.empty())
            tools.slangc = SLANG_TEST_SLANGC;
        tools.filecheck = SLANG_TEST_FILECHECK;
        std::string joined;
        for (const std::string& line : run_test(*test, tools))
            joined += line + '\n';
        return joined;
    }

    /// @brief Returns where the directory is.
    /// @return Its path.
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

} // namespace slang::lang_test

#endif // SLANG_TESTS_LANG_RUNNER_TEST_DIR_HPP
