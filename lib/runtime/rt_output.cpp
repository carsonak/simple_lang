/// @file
/// @brief Printing to stdout, through a buffer, and to stderr.

#include "rt_format.hpp"
#include "rt_unwatched.hpp"

#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_string.h"

#include <array>
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <poll.h>
#include <string>
#include <string_view>
#if defined(__linux__)
#include <sys/syscall.h>
#endif
#include <unistd.h>
#include <utility>

namespace {

/// Memory above this size is not kept for the next text.
constexpr std::size_t kMostKept = std::size_t{1} << 16U;

/// @brief Writes all bytes to a file descriptor.
/// @param fd Where to.
/// @param bytes What.
/// @return 0, or the `errno` of the failure.
int write_all(int fd, std::string_view bytes)
{
    while (!bytes.empty()) {
        const ssize_t n = ::write(fd, bytes.data(), bytes.size());
        if (n >= 0) {
            bytes.remove_prefix(static_cast<std::size_t>(n));
        } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
            pollfd ready{.fd = fd, .events = POLLOUT, .revents = 0};
            (void)::poll(&ready, 1, -1);
        } else if (errno != EINTR) {
            return errno;
        }
    }
    return 0;
}

/// @brief Stdout, whose bytes are collected before they are written.
///
/// There is one, which is never destroyed: threads may print until the end.
class Output {
public:
    /// @brief Appends bytes that stay together.
    /// @param bytes Text of one call.
    /// @return 0, or the `errno` of a failure.
    int print(std::string_view bytes)
    {
        const std::lock_guard lock(mutex_);
        int error = 0;
        if (bytes.size() > buffer_.size() - used_)
            error = write_out();
        if (error == 0 && bytes.size() > buffer_.size())
            return write_all(STDOUT_FILENO, bytes);
        if (error == 0 && !bytes.empty()) {
            std::memcpy(buffer_.data() + used_, bytes.data(), bytes.size());
            used_ += bytes.size();
        }
        return error == 0 && is_terminal_ ? write_out() : error;
    }

    /// @brief Writes what has been collected.
    /// @return 0, or the `errno` of the failure.
    int flush()
    {
        const std::lock_guard lock(mutex_);
        return write_out();
    }

    /// @brief Writes what has been collected, without a lock.
    SLANG_RT_UNWATCHED void rescue() const
    {
#if defined(__linux__)
        // ThreadSanitizer replaces write() with a function of its own.
        (void)::syscall(SYS_write, STDOUT_FILENO, buffer_.data(),
                        used_.load());
#else
        (void)!::write(STDOUT_FILENO, buffer_.data(), used_.load());
#endif
    }

private:
    /// @brief Empties the buffer; what cannot be written is lost.
    /// @return 0, or the `errno` of the failure.
    int write_out()
    {
        return write_all(STDOUT_FILENO,
                         {buffer_.data(), used_.exchange(0)});
    }

    std::mutex mutex_;
    std::array<char, std::size_t{1} << 16U> buffer_;
    std::atomic<std::size_t> used_ = 0;
    const bool is_terminal_ = ::isatty(STDOUT_FILENO) != 0;
};

/// The only Output, once something was printed.
std::atomic<Output*> g_stdout{nullptr};

/// @brief Stops the program after a failure to write.
/// @param error `errno` of the failure, or 0 for none.
void check_written(int error)
{
    if (error == 0)
        return;
    if (error == EPIPE) {
        // Nobody reads any more. That ends a program quietly, also when the one
        // that started it has told it to ignore the signal.
        (void)std::signal(SIGPIPE, SIG_DFL);
        (void)std::raise(SIGPIPE);
    }
    const std::string message =
        std::format("cannot write to stdout: {}", std::strerror(error));
    slang_rt_panic("RT0018", message.c_str());
}

/// @brief Returns stdout, and sees to it that it is written at the end.
/// @return The only Output.
Output& output()
{
    static Output* const the_one = [] {
        auto* out = new Output;
        g_stdout.store(out);
        (void)std::atexit(slang_rt_stdout_finish);
        return out;
    }();
    return *the_one;
}

/// @brief Memory that a thread keeps from one text to the next.
struct Kept {
    Kept() = default;
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;
    ~Kept() { std::free(data); }

    char* data = nullptr;
    std::size_t cap = 0;
};

thread_local Kept t_kept;

} // namespace

/// @cond
extern "C" {

void slang_rt_print_begin(SlangString* out)
{
    // A `fmt` method may print while its value is printed: it finds nothing.
    *out = SlangString{.data = std::exchange(t_kept.data, nullptr),
                       .length = 0,
                       .cap = std::exchange(t_kept.cap, 0),
                       .region = nullptr,
                       .gen = 0};
}

void slang_rt_print_end(SlangString* text, int32_t newline, int32_t to_stderr)
{
    if (newline != 0)
        slang::runtime::append(*text, "\n");
    const std::string_view bytes(text->length > 0 ? text->data : "",
                                 text->length);
    if (to_stderr != 0) {
        // What was printed before comes first.
        check_written(-slang_rt_stdout_flush());
        (void)write_all(STDERR_FILENO, bytes);
    } else {
        check_written(output().print(bytes));
    }
    if (t_kept.data == nullptr && text->cap <= kMostKept) {
        t_kept.data = text->data;
        t_kept.cap = text->cap;
    } else {
        std::free(text->data);
    }
    *text = SlangString{};
}

int32_t slang_rt_stdout_flush(void)
{
    Output* const out = g_stdout.load();
    return out != nullptr ? -out->flush() : 0;
}

void slang_rt_stdout_finish(void) { check_written(-slang_rt_stdout_flush()); }

SLANG_RT_UNWATCHED void slang_rt_stdout_rescue(void)
{
    if (const Output* const out = g_stdout.load())
        out->rescue();
}

} // extern "C"
/// @endcond
