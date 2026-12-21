/// @file
/// @brief `slang_lang_tests`: runs the language tests in the given directories.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#if defined(__linux__)
#include <sys/resource.h>
#endif
#include <thread>
#include <vector>

#include "runner/batch_worker.hpp"
#include "runner/lang_test.hpp"

namespace {

/// @brief Writes a test that did not pass.
/// @param name Path of the test.
/// @param report What went wrong.
void print_failure(const std::string& name, const std::vector<std::string>& report)
{
    std::cout << "FAILED " << name << '\n';
    for (const std::string& line : report)
        std::cout << "    " << line << '\n';
}

} // namespace

/// @brief Runs every test below the paths on the command line.
/// @param argc Number of arguments.
/// @param argv Paths, or none for `tests/lang`; `--slangc=<path>` names another
///             compiler, `-j<n>` the number of tests at a time, `--shard=K/N`
///             runs shard K of N, `--no-batch` disables persistent `slangc`
///             workers, and `--examples` takes the examples in documents and
///             in the comments of std from the paths after it. With `--asan` or
///             `--race` only the tests that run are taken, built with that flag.
/// @return `0` when there are tests and all of them passed, otherwise `1`.
int main(int argc, char* argv[])
{
    using namespace slang::lang_test;

#if defined(__linux__)
    // Skip piped crash reporters (e.g. Ubuntu apport) on trapping tests.
    struct rlimit rl {};
    if (::getrlimit(RLIMIT_CORE, &rl) == 0 && rl.rlim_max >= 1) {
        rl.rlim_cur = 1;
        (void)::setrlimit(RLIMIT_CORE, &rl);
    }
#endif

    // A compiler built with AddressSanitizer runs programs in itself. Running
    // out of memory must reach them, as it does without the sanitizer.
    const char* asan = std::getenv("ASAN_OPTIONS");
    setenv("ASAN_OPTIONS",
           (std::string(asan != nullptr ? asan : "") +
            ":allocator_may_return_null=1")
               .c_str(),
           1);

    Tools tools{
        .slangc = SLANG_TEST_SLANGC,
        .filecheck = SLANG_TEST_FILECHECK,
        .bless = std::getenv("SLANG_BLESS") != nullptr,
    };
    std::size_t jobs = std::max(1U, std::thread::hardware_concurrency());
    std::size_t shard_index = 0;
    std::size_t shard_total = 1;
    bool use_batch = true;
    TestList all;
    bool examples = false;
    const auto add = [&](const std::filesystem::path& path) {
        TestList found = examples ? find_examples(path) : find_tests(path);
        std::ranges::move(found.tests, std::back_inserter(all.tests));
        std::ranges::move(found.problems, std::back_inserter(all.problems));
    };
    bool has_path = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg.starts_with("--slangc=")) {
            tools.slangc = std::filesystem::absolute(arg.substr(9));
        } else if (arg.starts_with("-j")) {
            jobs = std::max<std::size_t>(1, std::strtoul(argv[i] + 2, nullptr, 10));
        } else if (arg.starts_with("--shard=")) {
            const std::string_view spec = arg.substr(8);
            const std::size_t slash = spec.find('/');
            if (slash == std::string_view::npos) {
                std::cerr << "invalid --shard (expected K/N): " << spec << '\n';
                return 1;
            }
            shard_index = std::strtoull(std::string(spec.substr(0, slash)).c_str(),
                                        nullptr, 10);
            shard_total = std::strtoull(std::string(spec.substr(slash + 1)).c_str(),
                                        nullptr, 10);
            if (shard_total == 0 || shard_index >= shard_total) {
                std::cerr << "invalid --shard (need 0 <= K < N): " << spec << '\n';
                return 1;
            }
        } else if (arg == "--no-batch") {
            use_batch = false;
        } else if (arg == "--asan" || arg == "--race") {
            tools.sanitizer = arg;
        } else if (arg == "--examples") {
            examples = true;
        } else if (arg.starts_with('-')) {
            std::cerr << "unknown option '" << arg << "'\n";
            return 1;
        } else {
            add(arg);
            has_path = true;
        }
    }
    if (!has_path)
        add("tests/lang");

    if (!tools.sanitizer.empty()) {
        // Addresses of libc's source lines are not worth asking a server for.
        setenv("DEBUGINFOD_URLS", "", 1);
        std::erase_if(all.tests, [](const LangTest& test) {
            return !test.is_test_files && test.kind != Kind::Run &&
                   test.kind != Kind::Trap;
        });
    }

    if (shard_total > 1) {
        std::vector<LangTest> sharded;
        for (std::size_t i = 0; i < all.tests.size(); ++i) {
            if (i % shard_total == shard_index)
                sharded.push_back(std::move(all.tests[i]));
        }
        all.tests = std::move(sharded);
        if (shard_index != 0)
            all.problems.clear();
    }

    for (const std::string& problem : all.problems)
        std::cout << "FAILED " << problem << '\n';
    std::atomic<std::size_t> next = 0;
    std::atomic<std::size_t> failures = 0;
    std::mutex output;
    {
        std::vector<std::jthread> workers;
        for (std::size_t i = 0; i < std::min(jobs, all.tests.size()); ++i) {
            workers.emplace_back([&] {
                BatchWorker worker(tools.slangc);
                Tools thread_tools = tools;
                if (use_batch)
                    thread_tools.worker = &worker;
                for (std::size_t at = next++; at < all.tests.size(); at = next++) {
                    const LangTest& test = all.tests[at];
                    const auto report = run_test(test, thread_tools);
                    if (report.empty())
                        continue;
                    ++failures;
                    const std::scoped_lock lock(output);
                    print_failure(std::filesystem::relative(test.path).string(),
                                  report);
                }
            });
        }
    }
    std::cout << all.tests.size() - failures << " of " << all.tests.size()
              << " tests passed";
    if (!all.problems.empty())
        std::cout << ", " << all.problems.size() << " problems";
    std::cout << '\n';
    if (all.tests.empty())
        std::cout << "no tests found\n";
    return failures == 0 && all.problems.empty() && !all.tests.empty() ? 0 : 1;
}
