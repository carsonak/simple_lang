/// @file
/// @brief Finds and runs the tests for `slangc test`.

#include "test_command.hpp"

#include <algorithm>
#include <atomic>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include "slang/support/format.hpp"
#include "slang/support/process.hpp"

namespace slang::driver {

namespace fs = std::filesystem;

namespace {

/// Most bytes kept of what a test prints on each stream.
constexpr std::size_t kOutputLimit = 64 * 1024;

/// @brief Collects the directories with test files below a directory.
/// @param root Directory to search.
/// @param found Receives them.
void search_directory(const fs::path& root, std::set<fs::path>& found)
{
    std::error_code ec;
    for (fs::recursive_directory_iterator it(
             root, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator{}; it.increment(ec)) {
        if (it->is_directory(ec)) {
            if (it->path().filename().string().starts_with('.') ||
                fs::exists(it->path() / "slang.toml", ec))
                it.disable_recursion_pending();
        } else if (module::is_test_file(it->path())) {
            found.insert(it->path().parent_path().lexically_normal());
        }
    }
}

/// @brief Finds the code of the trap that stopped a program.
/// @param result How the program ended.
/// @return For example `RT0010`; empty when no trap stopped it.
std::string_view trap_code(const support::ProcessResult& result)
{
    constexpr std::string_view kStart = "panic[";
    if (result.signal == 0)
        return {};
    const std::string_view text = result.err;
    std::size_t at = 0;
    if (!text.starts_with(kStart)) {
        at = text.find("\npanic[");
        if (at == std::string_view::npos)
            return {};
        ++at;
    }
    at += kStart.size();
    const std::size_t end = text.find("]: ", at);
    return end == std::string_view::npos ? std::string_view{}
                                         : text.substr(at, end - at);
}

/// @brief Counts the checks of a test that did not hold.
/// @param err What the test wrote to stderr.
/// @return Number of lines that report one.
std::size_t count_failed_checks(std::string_view err)
{
    constexpr std::string_view kStart = "check failed: ";
    std::size_t count = 0;
    while (!err.empty()) {
        if (err.starts_with(kStart))
            ++count;
        err.remove_prefix(std::min(err.find('\n'), err.size() - 1) + 1);
    }
    return count;
}

/// @brief Says what is wrong with the way in which a test ended.
/// @param test Test that ran.
/// @param result How it ended.
/// @param timeout Its time limit.
/// @return The reason, or an empty string when it passed.
std::string find_failure(const TestCase& test,
                         const support::ProcessResult& result,
                         std::chrono::seconds timeout)
{
    const std::size_t checks = count_failed_checks(result.err);
    const std::string failed =
        checks == 0 ? ""
                    : support::format("{} check{} failed", checks,
                                      checks == 1 ? "" : "s");
    const auto also = [&failed](std::string end) {
        return failed.empty() ? end : support::format("{}, and it {}", failed, end);
    };
    if (result.timed_out)
        return also(support::format("ran for more than {} s", timeout.count()));
    const std::string_view trap = trap_code(result);
    if (checks != 0 && (trap == test.traps || trap.empty()))
        return failed;
    if (test.traps.empty() ? result.succeeded() : trap == test.traps)
        return {};
    const std::string end =
        trap.empty() ? support::format("ended with {}", result.describe())
                     : support::format("stopped with {}", trap);
    return test.traps.empty()
               ? also(end)
               : also(support::format("{}, not with {}", end, test.traps));
}

/// @brief Writes the last lines of a text, indented.
/// @param text Output of a test.
/// @param out Destination.
void write_indented(std::string_view text, std::ostream& out)
{
    constexpr std::ptrdiff_t kMostLines = 200;
    const auto lines = std::ranges::count(text, '\n');
    if (lines > kMostLines) {
        out << "    ... " << lines - kMostLines << " lines left out\n";
        for (auto i = lines; i > kMostLines; --i)
            text.remove_prefix(text.find('\n') + 1);
    }
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        out << "    " << text.substr(0, end) << '\n';
        text.remove_prefix(std::min(end + 1, text.size()));
    }
}

} // namespace

std::expected<TestSelection, std::string>
find_test_modules(std::span<const std::string> paths,
                  const module::ModuleSearchConfig& cfg)
{
    TestSelection selection;
    std::set<fs::path> directories;
    std::error_code ec;
    for (const std::string& name : paths) {
        const fs::path path = fs::path(name).lexically_normal();
        if (fs::is_directory(path, ec)) {
            search_directory(path, directories);
        } else if (!fs::exists(path, ec)) {
            return std::unexpected(support::format("'{}' does not exist", name));
        } else if (!module::is_test_file(path)) {
            return std::unexpected(support::format(
                "'{}' is not a test file; their names end with '_test.sl'",
                name));
        } else {
            directories.insert(path.has_parent_path() ? path.parent_path()
                                                      : fs::path("."));
            selection.files.insert(fs::canonical(path, ec));
        }
    }
    std::set<fs::path> seen;
    for (const fs::path& directory : directories) {
        if (seen.insert(fs::canonical(directory, ec)).second)
            selection.modules.push_back(
                TestModule{.name = module::module_name_of(directory, cfg),
                           .directory = directory});
    }
    return selection;
}

int run_test_cases(const std::filesystem::path& exe,
                   std::span<const TestCase> tests,
                   TestLimits limits, std::ostream& out)
{
    struct Outcome {
        bool has_run = false;
        std::string failure;
        support::ProcessResult result;
    };
    std::vector<Outcome> outcomes(tests.size());
    std::atomic<std::size_t> next = 0;
    std::atomic<bool> stop = false;
    const auto work = [&] {
        for (std::size_t i = next++; i < tests.size() && !stop; i = next++) {
            const fs::path own = exe.parent_path() / std::to_string(i);
            auto result = support::run_process(support::ProcessRequest{
                .args = {exe.string(), std::to_string(i), own.string(),
                         limits.fail_fast ? "1" : "0"},
                .directory = tests[i].file.parent_path(),
                .timeout = limits.timeout,
                .output_limit = kOutputLimit,
                .stop = &stop,
            });
            std::error_code ec;
            fs::remove_all(own, ec);
            // It was ended because of another test, which says nothing about it.
            if (stop && !(result && result->succeeded()))
                continue;
            outcomes[i].has_run = true;
            if (!result) {
                outcomes[i].failure = std::move(result.error());
            } else {
                outcomes[i].failure =
                    find_failure(tests[i], *result, limits.timeout);
                if (!outcomes[i].failure.empty())
                    outcomes[i].result = *std::move(result);
            }
            if (limits.fail_fast && !outcomes[i].failure.empty())
                stop = true;
        }
    };
    {
        const std::size_t cores =
            std::max(1U, std::thread::hardware_concurrency());
        std::vector<std::jthread> workers;
        for (std::size_t i = 1; i < std::min(cores, tests.size()); ++i)
            workers.emplace_back(work);
        work();
    }

    std::size_t failed = 0;
    std::size_t left_out = 0;
    for (std::size_t i = 0; i < tests.size(); ++i) {
        const auto& [has_run, failure, result] = outcomes[i];
        if (!has_run)
            ++left_out;
        if (failure.empty())
            continue;
        ++failed;
        out << "FAILED " << tests[i].name << " (" << tests[i].file.string()
            << ':' << tests[i].line << "): " << failure << '\n';
        write_indented(result.out, out);
        write_indented(result.err, out);
    }
    out << tests.size() - failed - left_out << " passed";
    if (failed != 0)
        out << ", " << failed << " failed";
    if (left_out != 0)
        out << ", " << left_out << " not run";
    out << '\n';
    return failed == 0 ? 0 : 1;
}

} // namespace slang::driver
