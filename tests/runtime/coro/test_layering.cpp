/// @file
/// @brief Reads the sources of the concurrency runtime and looks for what goes past its
///        layers: threading that the simulator could not see, and calls of the system
///        outside of the few files that another system has to replace.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {

/// What only the threading layer may use. `std::memory_order` is fine.
constexpr std::array<std::string_view, 13> kLayerOnly{
    "std::atomic", "std::mutex",  "std::shared_mutex", "std::condition_variable",
    "std::thread", "std::jthread", "std::this_thread",  "std::chrono",
    "thread_local", "pthread_",    "__atomic_",         "futex",
    "sched_yield"};

/// Files that stand between the runtime and the system.
constexpr std::array<std::string_view, 7> kSystemFiles{
    "real_sync.hpp",     "real_sync.cpp",     "epoll_poller.cpp", "posix_io.cpp",
    "posix_process.cpp", "running_calls.cpp", "usable_cores.cpp"};

/// @brief Tells whether a line includes a header of the system: those that C++ does not
///        define end in `.h`.
/// @param line Code of a line.
/// @return Whether it does.
bool includes_system_header(std::string_view line)
{
    return line.starts_with("#include <") && line.contains(".h>");
}

/// @brief Removes the comment of a line, which may name anything.
/// @param line Line of a source.
/// @return The part before `//`.
std::string_view code_of(std::string_view line) { return line.substr(0, line.find("//")); }

} // namespace

TEST_CASE("The concurrency runtime uses threads through one layer only", "[runtime][coro]")
{
    const std::filesystem::path folder = SLANG_COROUTINE_SOURCES;
    int files = 0;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        const std::string name = entry.path().filename().string();
        if (name.starts_with("real_sync."))
            continue;
        ++files;
        std::ifstream source(entry.path());
        std::string line;
        for (int number = 1; std::getline(source, line); ++number) {
            for (const std::string_view word : kLayerOnly) {
                INFO(name << ':' << number << " names " << word);
                CHECK_FALSE(code_of(line).contains(word));
            }
        }
    }
    CHECK(files > 20);
}

TEST_CASE("Few files of the concurrency runtime call the system", "[runtime][coro]")
{
    const std::filesystem::path folder = SLANG_COROUTINE_SOURCES;
    for (const auto& entry : std::filesystem::directory_iterator(folder)) {
        const std::string name = entry.path().filename().string();
        if (std::ranges::contains(kSystemFiles, name))
            continue;
        std::ifstream source(entry.path());
        std::string line;
        for (int number = 1; std::getline(source, line); ++number) {
            INFO(name << ':' << number << ": " << line);
            CHECK_FALSE(includes_system_header(code_of(line)));
        }
    }
}
