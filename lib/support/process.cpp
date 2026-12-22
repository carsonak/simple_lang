/// @file
/// @brief Implementation of slang::support::run_process with posix_spawn.

#include "slang/support/process.hpp"

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <optional>
#include <string_view>

#include "slang/support/format.hpp"

namespace slang::support {

namespace {

using Clock = std::chrono::steady_clock;

/// Longest wait before looking whether the program ended while something it
/// started still holds its output open.
constexpr std::chrono::milliseconds kCheckInterval{50};

/// @brief Closes a file descriptor with its scope.
class Fd {
public:
    Fd() = default;
    /// @brief Takes over a descriptor.
    /// @param fd Descriptor, or -1.
    explicit Fd(int fd) noexcept : fd_(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { reset(); }

    /// @brief Closes the descriptor and takes over another.
    /// @param fd New descriptor, or -1.
    void reset(int fd = -1) noexcept
    {
        if (fd_ >= 0)
            ::close(fd_);
        fd_ = fd;
    }
    /// @brief Returns the descriptor.
    /// @return The descriptor, or -1.
    [[nodiscard]] int get() const noexcept { return fd_; }

private:
    int fd_ = -1;
};

/// @brief Describes the last system error.
/// @param what What failed.
/// @return Error for the caller of run_process().
std::unexpected<std::string> system_error(std::string_view what)
{
    return std::unexpected(support::format("{}: {}", what, std::strerror(errno)));
}

/// @brief Moves what is waiting in a pipe to a string, up to 4 MiB a call.
/// @param pipe Non-blocking read end; closed at the end of the output.
/// @param text String to extend.
/// @param limit Most bytes to keep, 0 for all. The last ones are kept, since they
///              tell how the program ended.
void drain(Fd& pipe, std::string& text, std::size_t limit)
{
    std::array<char, 65536> chunk;
    // Not until it is empty: a program that never stops printing would keep
    // the caller from looking at the time.
    constexpr int kMostReads = 64;
    for (int i = 0; i < kMostReads && pipe.get() >= 0; ++i) {
        const ssize_t n = ::read(pipe.get(), chunk.data(), chunk.size());
        if (n > 0) {
            text.append(chunk.data(), static_cast<std::size_t>(n));
            if (limit != 0 && text.size() > limit)
                text.erase(0, text.size() - limit);
        } else if (n == 0 || (errno != EINTR && errno != EAGAIN))
            pipe.reset();
        else if (errno == EAGAIN)
            return;
    }
}

/// @brief Opens what the program reads as standard input.
/// @param input Its content. A file holds it, so that nothing has to write
///              while the program runs.
/// @param fd Receives the descriptor.
/// @return `false` when that failed; `errno` says why.
bool open_input(std::string_view input, Fd& fd)
{
    if (input.empty()) {
        fd.reset(::open("/dev/null", O_RDONLY | O_CLOEXEC));
        return fd.get() >= 0;
    }
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(std::tmpfile(),
                                                               &std::fclose);
    if (file == nullptr ||
        std::fwrite(input.data(), 1, input.size(), file.get()) != input.size() ||
        std::fflush(file.get()) != 0)
        return false;
    fd.reset(::fcntl(::fileno(file.get()), F_DUPFD_CLOEXEC, 0));
    return fd.get() >= 0 && ::lseek(fd.get(), 0, SEEK_SET) == 0;
}

/// @brief Makes the environment of the program.
/// @param changes ProcessRequest::environment.
/// @return Every variable as `NAME=value`.
std::vector<std::string> make_environment(const std::vector<std::string>& changes)
{
    const auto name_of = [](std::string_view variable) {
        return variable.substr(0, variable.find('='));
    };
    std::vector<std::string> variables;
    for (char** at = environ; *at != nullptr; ++at) {
        if (std::ranges::find(changes, name_of(*at), name_of) == changes.end())
            variables.emplace_back(*at);
    }
    std::ranges::copy_if(changes, std::back_inserter(variables),
                         [](std::string_view change) { return change.contains('='); });
    return variables;
}

/// @brief Returns the pointers that the system's functions take.
/// @param texts Texts, which must live as long as the result is used.
/// @return A pointer to each, and a null pointer at the end.
std::vector<char*> pointers_to(std::vector<std::string>& texts)
{
    std::vector<char*> out;
    for (std::string& text : texts)
        out.push_back(text.data());
    out.push_back(nullptr);
    return out;
}

/// @brief Starts the program with its three standard streams.
/// @param request What to run.
/// @param in Standard input.
/// @param out Write end of the pipe for standard output.
/// @param err Write end of the pipe for standard error.
/// @return Process id, or why it could not be started.
std::expected<pid_t, std::string> spawn(const ProcessRequest& request, int in,
                                        int out, int err)
{
    std::vector<std::string> args = request.args;
    const std::vector<char*> argv = pointers_to(args);
    std::vector<std::string> variables = make_environment(request.environment);
    const std::vector<char*> envp = pointers_to(variables);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in, STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, out, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err, STDERR_FILENO);
    if (!request.directory.empty()) {
        posix_spawn_file_actions_addchdir_np(&actions,
                                             request.directory.c_str());
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0);

    pid_t pid = 0;
    const int rc = ::posix_spawnp(&pid, argv[0], &actions, &attributes,
                                  argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (rc != 0) {
        return std::unexpected(
            support::format("cannot run '{}': {}", args[0], std::strerror(rc)));
    }
    return pid;
}

} // namespace

std::string ProcessResult::describe() const
{
    if (timed_out)
        return "ran too long";
    if (signal != 0)
        return support::format("signal {} ({})", signal, ::strsignal(signal));
    return support::format("exit status {}", status);
}

std::expected<ProcessResult, std::string>
run_process(const ProcessRequest& request)
{
    if (request.args.empty())
        return std::unexpected("no program to run");

    Fd in;
    if (!open_input(request.input, in))
        return system_error("cannot pass the input");
    std::array<int, 2> ends{};
    if (::pipe2(ends.data(), O_CLOEXEC) != 0)
        return system_error("cannot make a pipe");
    Fd out_read(ends[0]);
    Fd out_write(ends[1]);
    if (::pipe2(ends.data(), O_CLOEXEC) != 0)
        return system_error("cannot make a pipe");
    Fd err_read(ends[0]);
    Fd err_write(ends[1]);
    ::fcntl(out_read.get(), F_SETFL, O_NONBLOCK);
    ::fcntl(err_read.get(), F_SETFL, O_NONBLOCK);

    const auto pid =
        spawn(request, in.get(), out_write.get(), err_write.get());
    if (!pid)
        return std::unexpected(pid.error());
    // Otherwise the pipes never reach their end.
    out_write.reset();
    err_write.reset();

    ProcessResult result;
    const auto deadline = Clock::now() + request.timeout;
    int wait_status = 0;
    while (true) {
        std::array<pollfd, 2> pipes{
            pollfd{.fd = out_read.get(), .events = POLLIN, .revents = 0},
            pollfd{.fd = err_read.get(), .events = POLLIN, .revents = 0},
        };
        const bool open = out_read.get() >= 0 || err_read.get() >= 0;
        // Without output to wait for, the end is near: look more often.
        ::poll(pipes.data(), pipes.size(),
               open ? static_cast<int>(kCheckInterval.count()) : 1);
        drain(out_read, result.out, request.output_limit);
        drain(err_read, result.err, request.output_limit);

        // Its number stays taken until it is collected, so the group that is killed
        // cannot be another one.
        siginfo_t ended{};
        if (::waitid(P_PID, static_cast<id_t>(*pid), &ended,
                     WEXITED | WNOHANG | WNOWAIT) == 0) {
            if (ended.si_pid == *pid) {
                ::kill(-*pid, SIGKILL);
                break;
            }
        } else if (errno != EINTR)
            return system_error("cannot wait for the program");
        if (request.timeout.count() > 0 && Clock::now() >= deadline &&
            !result.timed_out) {
            result.timed_out = true;
            ::kill(-*pid, SIGKILL);
        }
        if (request.stop != nullptr && request.stop->load())
            ::kill(-*pid, SIGKILL);
    }
    while (::waitpid(*pid, &wait_status, 0) < 0 && errno == EINTR) {
    }
    // What it wrote just before its end.
    drain(out_read, result.out, request.output_limit);
    drain(err_read, result.err, request.output_limit);
    if (WIFSIGNALED(wait_status))
        result.signal = WTERMSIG(wait_status);
    else
        result.status = WEXITSTATUS(wait_status);
    return result;
}

} // namespace slang::support
