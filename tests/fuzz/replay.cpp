/// @file
/// @brief `slang_fuzz_replay`: makes the checks of the fuzzers on files and on
///        random inputs, with any compiler and without a fuzzer.

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <mutex>
#include <random>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "mistakes.hpp"
#include "references.hpp"
#include "targets.hpp"

namespace {

/// @brief Collects the `.sl` files below a directory, in a fixed order.
/// @param path Directory or file.
/// @param files Receives the content of each.
void read_files(const std::filesystem::path& path, std::vector<std::string>& files)
{
    std::vector<std::filesystem::path> found;
    if (std::filesystem::is_directory(path)) {
        for (const auto& entry :
             std::filesystem::recursive_directory_iterator(path)) {
            if (entry.path().extension() == ".sl")
                found.push_back(entry.path());
        }
        std::ranges::sort(found);
    } else {
        found.push_back(path);
    }
    for (const auto& file : found) {
        std::ifstream in(file, std::ios::binary);
        files.emplace_back(std::istreambuf_iterator<char>(in),
                           std::istreambuf_iterator<char>());
    }
}

/// @brief Returns the memory that this process holds, in MB; 0 if unknown.
std::size_t resident_mb()
{
    std::size_t total = 0;
    std::size_t pages = 0;
    std::ifstream("/proc/self/statm") >> total >> pages;
    return pages * static_cast<std::size_t>(::sysconf(_SC_PAGESIZE)) / (1U << 20U);
}

/// @brief Ends this process when one input takes too much memory or time.
///
/// The compiler may have a bug that allocates without end, which would
/// otherwise take the memory of the whole machine.
class Watchdog {
public:
    /// @brief Names the input that is checked from now on.
    void start(const std::string& name)
    {
        const std::scoped_lock lock(mutex_);
        name_ = name;
        memory_ = resident_mb();
        since_ = Clock::now();
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr std::size_t kMostGrowthMb = 1024;
    static constexpr std::chrono::seconds kMostTime{240};

    void watch(const std::stop_token& stop)
    {
        while (!stop.stop_requested()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            const std::scoped_lock lock(mutex_);
            const bool is_large = resident_mb() > memory_ + kMostGrowthMb;
            if (!is_large && Clock::now() - since_ < kMostTime)
                continue;
            std::cout << "FAILED " << name_ << ": took too much "
                      << (is_large ? "memory" : "time") << std::endl;
            std::_Exit(1);
        }
    }

    std::mutex mutex_;
    std::string name_;
    std::size_t memory_ = resident_mb();
    Clock::time_point since_ = Clock::now();
    // Last, so that it ends before what it uses.
    std::jthread thread_{[this](const std::stop_token& stop) { watch(stop); }};
};

/// @brief Makes random bytes, the same for the same seed everywhere.
std::vector<std::uint8_t> random_bytes(std::uint32_t seed, std::size_t count)
{
    std::mt19937 random(seed);
    std::vector<std::uint8_t> bytes(count);
    std::ranges::generate(bytes, [&random] {
        return static_cast<std::uint8_t>(random() & 0xFFU);
    });
    return bytes;
}

} // namespace

/// @brief Checks files, then random inputs.
/// @param argc Number of arguments.
/// @param argv `programs`, `references`, `rejected` or `frontend`, files or
///             directories (not for `rejected`),
///             `--random=N` for N random inputs, `--seed=N` for the first of
///             them, `--shard=K/N` to run only shard K of N (0 <= K < N) while
///             keeping the full file list for RNG indexing, `--print` to write
///             each input, `--list` to print selected input ids without running
///             checks, and `--unused` to name unused table entries.
///             `SLANG_FUZZ_SEED_OFFSET` shifts `--seed` when set.
/// @return 0 when nothing was wrong.
int main(int argc, char* argv[])
{
    using namespace slang::fuzz;
    const std::span<char*> args(argv, static_cast<std::size_t>(argc));
    const std::string_view target = args.size() > 1 ? args[1] : "";
    if (target != "programs" && target != "references" &&
        target != "rejected" && target != "frontend") {
        std::cerr << "usage: slang_fuzz_replay "
                     "programs|references|rejected|frontend [--random=N] "
                     "[--seed=N] [--shard=K/N] [--print] [--list] [--unused] [files]\n";
        return 2;
    }
    std::vector<std::string> inputs;
    std::uint32_t count = 0;
    std::uint32_t seed = 0;
    std::size_t shard_index = 0;
    std::size_t shard_total = 1;
    bool print = false;
    bool list_only = false;
    bool unused = false;
    for (const std::string_view arg : args.subspan(2)) {
        if (arg.starts_with("--random="))
            count = static_cast<std::uint32_t>(
                std::strtoul(arg.data() + 9, nullptr, 10));
        else if (arg.starts_with("--seed="))
            seed = static_cast<std::uint32_t>(
                std::strtoul(arg.data() + 7, nullptr, 10));
        else if (arg.starts_with("--shard=")) {
            const std::string_view spec = arg.substr(8);
            const auto slash = spec.find('/');
            if (slash == std::string_view::npos) {
                std::cerr << "invalid --shard (expected K/N): " << spec << '\n';
                return 2;
            }
            shard_index = std::strtoull(std::string(spec.substr(0, slash)).c_str(),
                                        nullptr, 10);
            shard_total = std::strtoull(std::string(spec.substr(slash + 1)).c_str(),
                                        nullptr, 10);
            if (shard_total == 0 || shard_index >= shard_total) {
                std::cerr << "invalid --shard (need 0 <= K < N): " << spec << '\n';
                return 2;
            }
        } else if (arg == "--print")
            print = true;
        else if (arg == "--list")
            list_only = true;
        else if (arg == "--unused")
            unused = true;
        else
            read_files(arg, inputs);
    }
    if (const char* env_offset = std::getenv("SLANG_FUZZ_SEED_OFFSET");
        env_offset != nullptr && env_offset[0] != '\0') {
        seed += static_cast<std::uint32_t>(std::strtoul(env_offset, nullptr, 10));
    }
    const std::size_t files = inputs.size();
    std::size_t checked = 0;
    int failures = 0;
    Tally tally = target == "references" ? empty_tally()
                  : target == "rejected" ? empty_mistake_tally()
                                         : Tally{};
    Watchdog watchdog;
    for (std::size_t i = 0; i < files + count; ++i) {
        if (i % shard_total != shard_index)
            continue;
        ++checked;
        std::string input;
        Mistake mistake;
        std::string name = "input " + std::to_string(i + 1);
        if (i < files) {
            if (list_only) {
                std::cout << "file:" << i << '\n';
                continue;
            }
            input = inputs[i];
        } else {
            const auto number = seed + static_cast<std::uint32_t>(i - files);
            name = "--seed=" + std::to_string(number);
            if (list_only) {
                if (target == "frontend" && files != 0) {
                    std::mt19937 random(number);
                    const auto a = random() % files;
                    const auto b = random() % files;
                    std::cout << "seed:" << number << ':' << a << ':' << b << '\n';
                } else {
                    std::cout << "seed:" << number << '\n';
                }
                continue;
            }
            const auto bytes = random_bytes(number, target == "frontend" ? 64 : 16384);
            Choices choices(bytes);
            if (target == "programs") {
                input = generate_program(choices);
            } else if (target == "references") {
                watchdog.start(name);
                input = generate_references(choices, is_accepted, tally);
            } else if (target == "rejected") {
                mistake = make_mistake(choices, tally);
                input = mistake.wrong;
            } else if (files != 0) {
                std::mt19937 random(number);
                input = change_tokens(inputs[random() % files],
                                      inputs[random() % files], choices);
            }
        }
        watchdog.start(name);
        if (print)
            std::cout << "// " << name << ", " << resident_mb() << " MB\n" << input << std::endl;
        const std::string wrong =
            target == "programs"     ? check_program(input)
            : target == "references" ? check_references(input)
            : target == "rejected"   ? check_rejected(mistake)
                                     : check_text(input, &tally);
        if (!wrong.empty()) {
            ++failures;
            std::cout << "FAILED " << name << '\n' << wrong << std::endl;
        }
    }
    if (list_only)
        return 0;
    if (target == "frontend") {
        for (const auto& [stage, number] : tally)
            std::cout << number << ' ' << stage << '\n';
    }
    if (unused) {
        for (const auto& [entry, uses] : tally) {
            if (uses == 0)
                std::cout << "unused: " << entry << '\n';
        }
    }
    std::cout << checked - static_cast<std::size_t>(failures) << " of "
              << checked << " inputs passed\n";
    return failures == 0 ? 0 : 1;
}
