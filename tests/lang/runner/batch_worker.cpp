/// @file
/// @brief Persistent `slangc --batch` worker process implementation.

#include "batch_worker.hpp"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <charconv>
#include <chrono>
#include <cstring>
#include <format>
#include <string_view>

extern char** environ;

namespace slang::lang_test {

namespace {

constexpr std::size_t kMaxBatchRequests = 200;

bool write_all(int fd, std::string_view data) noexcept
{
    std::size_t off = 0;
    while (off < data.size()) {
        const ssize_t n = ::write(fd, data.data() + off, data.size() - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        off += static_cast<std::size_t>(n);
    }
    return true;
}

bool read_with_timeout(int fd, std::string& buf, std::size_t target_len,
                       std::chrono::steady_clock::time_point deadline,
                       bool& timed_out)
{
    while (buf.size() < target_len) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timed_out = true;
            return false;
        }
        const int ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now)
                .count() +
            1);
        struct pollfd pfd{.fd = fd, .events = POLLIN, .revents = 0};
        const int rc = ::poll(&pfd, 1, ms);
        if (rc < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (rc == 0) {
            timed_out = true;
            return false;
        }
        char tmp[8192];
        const ssize_t n = ::read(fd, tmp, sizeof(tmp));
        if (n <= 0) {
            if (n < 0 && errno == EINTR)
                continue;
            return false;
        }
        buf.append(tmp, static_cast<std::size_t>(n));
    }
    return true;
}

bool read_line_with_timeout(int fd, std::string& buf, std::string& line,
                            std::chrono::steady_clock::time_point deadline,
                            bool& timed_out)
{
    while (true) {
        const std::size_t nl = buf.find('\n');
        if (nl != std::string::npos) {
            line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            return true;
        }
        if (!read_with_timeout(fd, buf, buf.size() + 1, deadline, timed_out))
            return false;
    }
}

} // namespace

BatchWorker::BatchWorker(std::filesystem::path slangc)
    : slangc_(std::move(slangc))
{
}

BatchWorker::~BatchWorker()
{
    reset(false);
}

void BatchWorker::reset(bool force_kill) noexcept
{
    if (in_fd_ >= 0) {
        ::close(in_fd_);
        in_fd_ = -1;
    }
    if (out_fd_ >= 0) {
        ::close(out_fd_);
        out_fd_ = -1;
    }
    if (pid_ > 0) {
        if (force_kill)
            ::kill(pid_, SIGKILL);
        int status = 0;
        while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
        }
        pid_ = -1;
    }
    requests_ = 0;
}

std::expected<void, std::string> BatchWorker::ensure_started()
{
    if (pid_ > 0 && requests_ >= kMaxBatchRequests)
        reset(false);
    if (pid_ > 0)
        return {};

    int in_pipe[2]{-1, -1};
    int out_pipe[2]{-1, -1};
    if (::pipe2(in_pipe, O_CLOEXEC) != 0 || ::pipe2(out_pipe, O_CLOEXEC) != 0) {
        if (in_pipe[0] >= 0) ::close(in_pipe[0]);
        if (in_pipe[1] >= 0) ::close(in_pipe[1]);
        if (out_pipe[0] >= 0) ::close(out_pipe[0]);
        if (out_pipe[1] >= 0) ::close(out_pipe[1]);
        return std::unexpected(std::format("pipe2 failed: {}", std::strerror(errno)));
    }

    posix_spawn_file_actions_t actions;
    ::posix_spawn_file_actions_init(&actions);
    ::posix_spawn_file_actions_adddup2(&actions, in_pipe[0], STDIN_FILENO);
    ::posix_spawn_file_actions_adddup2(&actions, out_pipe[1], STDOUT_FILENO);
    ::posix_spawn_file_actions_adddup2(&actions, out_pipe[1], STDERR_FILENO);
    ::posix_spawn_file_actions_addclose(&actions, in_pipe[0]);
    ::posix_spawn_file_actions_addclose(&actions, in_pipe[1]);
    ::posix_spawn_file_actions_addclose(&actions, out_pipe[0]);
    ::posix_spawn_file_actions_addclose(&actions, out_pipe[1]);

    std::string exe = slangc_.string();
    std::string flag = "--batch";
    char* argv[] = {exe.data(), flag.data(), nullptr};
    pid_t child = -1;
    const int rc = ::posix_spawn(&child, exe.c_str(), &actions, nullptr, argv, environ);
    ::posix_spawn_file_actions_destroy(&actions);
    ::close(in_pipe[0]);
    ::close(out_pipe[1]);

    if (rc != 0) {
        ::close(in_pipe[1]);
        ::close(out_pipe[0]);
        return std::unexpected(
            std::format("posix_spawn '{}' failed: {}", exe, std::strerror(rc)));
    }
    pid_ = child;
    in_fd_ = in_pipe[1];
    out_fd_ = out_pipe[0];
    requests_ = 0;
    return {};
}

std::expected<support::ProcessResult, std::string>
BatchWorker::run(std::span<const std::string> args,
                 const std::filesystem::path& cwd,
                 std::chrono::seconds timeout)
{
    if (auto ok = ensure_started(); !ok)
        return std::unexpected(ok.error());

    const std::string cwd_str = cwd.string();
    std::string payload =
        std::format("REQ {} {}\n{}", cwd_str.size(), args.size(), cwd_str);
    for (const std::string& a : args)
        payload += std::format("{}\n{}", a.size(), a);
    payload.push_back('\n');

    if (!write_all(in_fd_, payload)) {
        reset(true);
        return support::ProcessResult{.status = 1,
                                      .err = "error[batch]: failed to send request"};
    }

    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::string rx;
    std::string header;
    bool timed_out = false;
    if (!read_line_with_timeout(out_fd_, rx, header, deadline, timed_out)) {
        reset(true);
        return support::ProcessResult{
            .status = timed_out ? -1 : 1,
            .timed_out = timed_out,
            .err = timed_out ? "" : "error[batch]: worker crashed or closed pipe",
        };
    }

    if (!header.starts_with("RES ")) {
        reset(true);
        return support::ProcessResult{
            .status = 1,
            .err = std::format("error[batch]: unexpected worker output: {}", header),
        };
    }
    int status = 1;
    std::size_t out_len = 0;
    std::size_t err_len = 0;
    const char* p = header.data() + 4;
    const char* end = header.data() + header.size();
    auto r1 = std::from_chars(p, end, status);
    if (r1.ec != std::errc{} || r1.ptr == end || *r1.ptr != ' ') {
        reset(true);
        return support::ProcessResult{.status = 1, .err = "error[batch]: bad status"};
    }
    auto r2 = std::from_chars(r1.ptr + 1, end, out_len);
    if (r2.ec != std::errc{} || r2.ptr == end || *r2.ptr != ' ') {
        reset(true);
        return support::ProcessResult{.status = 1, .err = "error[batch]: bad out_len"};
    }
    auto r3 = std::from_chars(r2.ptr + 1, end, err_len);
    if (r3.ec != std::errc{} || r3.ptr != end) {
        reset(true);
        return support::ProcessResult{.status = 1, .err = "error[batch]: bad err_len"};
    }

    if (!read_with_timeout(out_fd_, rx, out_len + err_len, deadline, timed_out)) {
        reset(true);
        return support::ProcessResult{
            .status = timed_out ? -1 : 1,
            .timed_out = timed_out,
            .err = timed_out ? "" : "error[batch]: worker truncated response",
        };
    }

    ++requests_;
    return support::ProcessResult{
        .status = status,
        .out = rx.substr(0, out_len),
        .err = rx.substr(out_len, err_len),
    };
}

} // namespace slang::lang_test
