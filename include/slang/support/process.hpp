/// @file
/// @brief Runs another program, captures what it prints, and limits its time.

#ifndef SLANG_SUPPORT_PROCESS_HPP
#define SLANG_SUPPORT_PROCESS_HPP

#include <atomic>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace slang::support {

/// @brief What to run, and how.
struct ProcessRequest {
    /// Program, searched in `PATH`, and its arguments. No shell is involved, so
    /// any character is safe.
    std::vector<std::string> args;
    std::string input = {};                   ///< Standard input of the program.
    std::filesystem::path directory = {};     ///< Where it runs; empty for here.
    /// Changes of the environment that it gets from this process: `NAME=value`
    /// sets a variable, and `NAME` alone removes it.
    std::vector<std::string> environment = {};
    std::chrono::milliseconds timeout{0};     ///< Time before it is killed; 0 for no limit.
    std::size_t output_limit = 0; ///< Last bytes kept of each output stream; 0 for all.
    /// When this becomes `true`, the program is killed; may be null.
    const std::atomic<bool>* stop = nullptr;
};

/// @brief How a program ended.
struct ProcessResult {
    int status = 0;         ///< Exit status; meaningless after a signal.
    int signal = 0;         ///< Signal that ended it, or 0.
    bool timed_out = false; ///< It was killed for running too long.
    std::string out = {};   ///< Standard output.
    std::string err = {};   ///< Standard error.

    /// @brief Returns whether the program ended by itself with status 0.
    /// @return `false` after another status, a signal, or a timeout.
    [[nodiscard]] bool succeeded() const noexcept
    {
        return status == 0 && signal == 0 && !timed_out;
    }

    /// @brief Describes the end in words.
    /// @return For example `exit status 1`, `signal 6`, or `ran too long`.
    [[nodiscard]] std::string describe() const;
};

/// @brief Runs a program and waits for it.
///
/// The program gets a process group of its own. When it has ended, or its time is up, the
/// whole group is killed, so nothing that it started is left behind.
/// @param request What to run.
/// @return How it ended, or why it could not be started.
[[nodiscard]] std::expected<ProcessResult, std::string>
run_process(const ProcessRequest& request);

} // namespace slang::support

#endif // SLANG_SUPPORT_PROCESS_HPP
