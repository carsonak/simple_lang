/// @file
/// @brief The functions of rt_io.h.

#include "coroutine_abi.hpp"
#include "io_handle.hpp"

#include "slang/runtime/rt_io.h"

#include <array>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <fcntl.h>
#include <unistd.h>

namespace {

using namespace slang::rt;

IoHandle* unwrap(SlangIo* io) { return reinterpret_cast<IoHandle*>(io); }
SlangIo* wrap(IoHandle* handle) { return reinterpret_cast<SlangIo*>(handle); }

/// @brief One try to read or write.
/// @param io Handle.
/// @param side Which of the two.
/// @param seen Set to the changes before the try.
/// @param call System call that gives a count, or -1 and sets errno.
/// @return As slang_rt_io_try_read().
template <class Call>
std::int64_t try_once(SlangIo* io, Side side, std::uint32_t* seen, Call call)
{
    *seen = unwrap(io)->changes(side);
    for (;;) {
        const ssize_t count = call(unwrap(io)->fd());
        if (count >= 0)
            return count;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return SLANG_IO_NOT_NOW;
        if (errno != EINTR)
            return -errno;
    }
}

} // namespace

extern "C" {

SlangIo* slang_rt_io_adopt(int32_t fd) { return wrap(new IoHandle(fd)); }

int32_t slang_rt_io_pipe(SlangIo** read_end, SlangIo** write_end)
{
    std::array<int, 2> ends{};
    if (::pipe2(ends.data(), O_CLOEXEC | O_NONBLOCK) != 0)
        return -errno;
    // Writing to a pipe that nobody reads is an error for the writer, not the end of the
    // program. Writing to stdout still ends it, see rt_output.cpp.
    static const auto ignored = std::signal(SIGPIPE, SIG_IGN);
    (void)ignored;
    *read_end = wrap(new IoHandle(ends[0]));
    *write_end = wrap(new IoHandle(ends[1]));
    return 0;
}

void slang_rt_io_close(SlangIo* io) { delete unwrap(io); }

int64_t slang_rt_io_try_read(SlangIo* io, uint8_t* buf, int64_t len, uint32_t* seen)
{
    if (len <= 0)
        return 0;
    return try_once(io, Side::Read, seen, [&](int fd) {
        return ::read(fd, buf, static_cast<std::size_t>(len));
    });
}

int64_t slang_rt_io_try_write(SlangIo* io, const uint8_t* buf, int64_t len, uint32_t* seen)
{
    if (len <= 0)
        return 0;
    return try_once(io, Side::Write, seen, [&](int fd) {
        return ::write(fd, buf, static_cast<std::size_t>(len));
    });
}

void slang_rt_io_wait(SlangIo* io, int32_t side, uint32_t /*seen*/)
{
    unwrap(io)->wait_in_thread(static_cast<Side>(side));
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_io_wait, ReadinessOperation, Nothing,
                          (SlangIo * io, int32_t side, uint32_t seen),
                          &unwrap(io)->watched(), static_cast<Side>(side), seen)

} // extern "C"
