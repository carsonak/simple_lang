/// @file
/// @brief Opening for the poller, and waiting without it.

#include "io_handle.hpp"

#include "scheduler.hpp"
#include "worker.hpp"

#include "slang/runtime/rt_panic.h"

#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <system_error>
#include <unistd.h>

namespace slang::rt {

IoHandle::IoHandle(int fd) noexcept : fd_(fd)
{
    const int flags = ::fcntl(fd, F_GETFL);
    if (flags >= 0 && (flags & O_NONBLOCK) == 0)
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

IoHandle::~IoHandle()
{
    if (Descriptor* const watched = watched_.load())
        Scheduler::current()->events().close(*watched);
    (void)::close(fd_); // even when it fails the descriptor is gone
}

Descriptor& IoHandle::watched()
{
    if (Descriptor* const descriptor = watched_.load())
        return *descriptor;
    const sync::LockScope scope(opening_);
    if (Descriptor* const descriptor = watched_.load())
        return *descriptor;
    int error = 0;
    Descriptor* const descriptor = Scheduler::current()->events().open(fd_, error);
    if (descriptor == nullptr) {
        const std::string reason = "the system cannot watch another descriptor: " +
                                   std::generic_category().message(error);
        slang_rt_panic("RT0003", reason.c_str());
    }
    watched_.store(descriptor);
    return *descriptor;
}

void IoHandle::wait_in_thread(Side side) const
{
    pollfd wanted{};
    wanted.fd = fd_;
    wanted.events = side == Side::Read ? POLLIN : POLLOUT;
    const BlockingScope makes_up_for_this_worker;
    while (::poll(&wanted, 1, -1) < 0 && errno == EINTR) {
    }
}

} // namespace slang::rt
