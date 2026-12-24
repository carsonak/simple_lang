/// @file
/// @brief system_io.hpp for systems with POSIX descriptors.

#include "descriptor.hpp"
#include "system_io.hpp"

#include "slang/runtime/rt_io.h"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace slang::rt {

namespace {

/// @brief Calls until no signal has interrupted it.
/// @param call System call that gives a count, or -1 and sets errno.
/// @return The count, SLANG_IO_NOT_NOW, or the error negated.
template <class Call> std::int64_t count_or_error(Call call) noexcept {
  for (;;) {
    const ssize_t count = call();
    if (count >= 0)
      return count;
    if (errno == EAGAIN) // on Linux and macOS, also EWOULDBLOCK
      return SLANG_IO_NOT_NOW;
    if (errno != EINTR)
      return -errno;
  }
}

/// @brief Asks the system about one side of a descriptor.
/// @param fd The descriptor.
/// @param side Reading or writing.
/// @param timeout_ms Longest wait; -1 for no limit.
/// @return As poll(): 0 when nothing has happened.
int poll_one(int fd, Side side, int timeout_ms) noexcept {
  pollfd wanted{};
  wanted.fd = fd;
  wanted.events = side == Side::Read ? POLLIN : POLLOUT;
  for (;;) {
    const int count = ::poll(&wanted, 1, timeout_ms);
    if (count >= 0 || errno != EINTR)
      return count;
  }
}

} // namespace

void make_non_blocking(int fd) noexcept {
  const int flags = ::fcntl(fd, F_GETFL);
  if (flags >= 0 && (flags & O_NONBLOCK) == 0)
    (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

void close_descriptor(int fd) noexcept {
  (void)::close(fd);
}

std::int32_t make_pipe(std::array<int, 2>& ends) noexcept {
#if defined(__APPLE__)
  // Without pipe2(), a program that another thread starts in between inherits the ends.
  if (::pipe(ends.data()) != 0)
    return -errno;
  for (const int fd : ends) {
    (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
    make_non_blocking(fd);
  }
#else
  if (::pipe2(ends.data(), O_CLOEXEC | O_NONBLOCK) != 0)
    return -errno;
#endif
  // Writing to a pipe that nobody reads is an error for the writer, not the end of the program.
  // Writing to stdout still ends it, see rt_output.cpp.
  static const auto kIgnored = std::signal(SIGPIPE, SIG_IGN);
  (void)kIgnored;
  return 0;
}

std::int64_t read_now(int fd, std::span<std::uint8_t> into) noexcept {
  return count_or_error([=] { return ::read(fd, into.data(), into.size()); });
}

std::int64_t write_now(int fd, std::span<const std::uint8_t> from) noexcept {
  return count_or_error([=] { return ::write(fd, from.data(), from.size()); });
}

std::int32_t copy_descriptor(int fd) noexcept {
  const int copy = ::fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
  return copy >= 0 ? copy : -errno;
}

bool is_ready(int fd, Side side) noexcept {
  return poll_one(fd, side, 0) != 0; // an error is for the call that follows
}

void wait_until_ready(int fd, Side side) noexcept {
  (void)poll_one(fd, side, -1);
}

} // namespace slang::rt
