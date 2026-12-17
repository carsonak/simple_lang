/// @file
/// @brief Failed checks and the directory of a test.

#include "slang/runtime/rt_test.h"
#include "slang/runtime/rt_os.h"

#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>

namespace {

/// Whether a `check` of this test did not hold.
std::atomic<bool> g_has_failed{false};

/// @brief Returns an argument of the program.
/// @param index Its place.
/// @return Its text, empty when there are fewer.
std::string_view argument(int64_t index)
{
    const SlangStr text = slang_rt_arg_at(index);
    return {text.ptr, static_cast<std::size_t>(text.len)};
}

/// @brief Adds a byte to the file that counts the failed checks.
void record_failure()
{
    if (argument(2).empty())
        return; // Started by hand: nobody counts.
    const std::string path = std::string(argument(2)) + ".checks";
    const int fd = ::open(path.c_str(),
                          O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    const bool is_written = fd >= 0 && ::write(fd, "x", 1) == 1;
    if (fd >= 0)
        ::close(fd);
    // A wrong count could turn a failure into a success.
    if (!is_written) {
        std::perror("cannot record a failed check");
        std::_Exit(1);
    }
}

} // namespace

/// @cond
extern "C" {

int64_t slang_rt_test_index(void)
{
    const std::string_view text = argument(1);
    int64_t index = -1;
    const auto [end, error] =
        std::from_chars(text.data(), text.data() + text.size(), index);
    return error == std::errc{} && end == text.data() + text.size() ? index
                                                                    : -1;
}

void slang_rt_test_check_failed(SlangString* text)
{
    g_has_failed.store(true);
    record_failure();
    // Ends the line of the message, and writes it after what was printed.
    slang_rt_print_end(text, 1, 1);
    if (argument(3) == "1")
        std::_Exit(1);
}

int64_t slang_rt_test_status(int64_t status)
{
    return g_has_failed.load() ? 1 : status;
}

SlangStr slang_rt_test_directory(void)
{
    const SlangStr path = slang_rt_arg_at(2);
    if (path.len == 0)
        return path;
    if (::mkdir(path.ptr, 0700) != 0 && errno != EEXIST)
        return SlangStr{.ptr = "", .len = 0};
    return path;
}

} // extern "C"
/// @endcond
