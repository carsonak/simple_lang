/// @file
/// @brief Non-blocking POSIX socket shims and Linux `epoll` netpoller for `std.net`.

#include "slang/runtime/rt_net_poll.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

int set_nonblock_cloexec(int fd) noexcept
{
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    const int fdflags = ::fcntl(fd, F_GETFD, 0);
    if (fdflags >= 0)
        ::fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC);
    return fd;
}

} // namespace

/// @cond
extern "C" {

int32_t slang_rt_os_socket(int32_t domain, int32_t type, int32_t proto)
{
    const int af = (domain == 2) ? AF_INET6 : AF_INET;
    const int stype = (type == 2) ? SOCK_DGRAM : SOCK_STREAM;
    const int fd =
        ::socket(af, stype | SOCK_NONBLOCK | SOCK_CLOEXEC, proto);
    return fd < 0 ? -errno : fd;
}

int32_t slang_rt_os_bind_v4(int32_t fd, uint32_t ip_be, uint16_t port)
{
    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ip_be;
    addr.sin_port = htons(port);
    return ::bind(fd, reinterpret_cast<const struct sockaddr*>(&addr),
                  sizeof(addr)) < 0
               ? -errno
               : 0;
}

int32_t slang_rt_os_listen(int32_t fd, int32_t backlog)
{
    return ::listen(fd, backlog > 0 ? backlog : 128) < 0 ? -errno : 0;
}

int32_t slang_rt_os_accept(int32_t fd, uint32_t* out_ip_be, uint16_t* out_port)
{
    struct sockaddr_in peer {};
    socklen_t len = sizeof(peer);
    const int cfd =
        ::accept(fd, reinterpret_cast<struct sockaddr*>(&peer), &len);
    if (cfd < 0)
        return -errno;
    set_nonblock_cloexec(cfd);
    if (out_ip_be != nullptr)
        *out_ip_be = peer.sin_addr.s_addr;
    if (out_port != nullptr)
        *out_port = ntohs(peer.sin_port);
    return cfd;
}

int32_t slang_rt_os_connect_v4(int32_t fd, uint32_t ip_be, uint16_t port)
{
    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ip_be;
    addr.sin_port = htons(port);
    return ::connect(fd, reinterpret_cast<const struct sockaddr*>(&addr),
                     sizeof(addr)) < 0
               ? -errno
               : 0;
}

int64_t slang_rt_os_sendto_v4(int32_t fd, const uint8_t* buf, int64_t len,
                              uint32_t ip_be, uint16_t port)
{
    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = ip_be;
    addr.sin_port = htons(port);
    const ssize_t n =
        ::sendto(fd, buf, static_cast<size_t>(len > 0 ? len : 0), 0,
                 reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr));
    return n < 0 ? -errno : static_cast<int64_t>(n);
}

int64_t slang_rt_os_recvfrom_v4(int32_t fd, uint8_t* buf, int64_t len,
                                uint32_t* out_ip_be, uint16_t* out_port)
{
    struct sockaddr_in peer {};
    socklen_t plen = sizeof(peer);
    const ssize_t n =
        ::recvfrom(fd, buf, static_cast<size_t>(len > 0 ? len : 0), 0,
                   reinterpret_cast<struct sockaddr*>(&peer), &plen);
    if (n < 0)
        return -errno;
    if (out_ip_be != nullptr)
        *out_ip_be = peer.sin_addr.s_addr;
    if (out_port != nullptr)
        *out_port = ntohs(peer.sin_port);
    return static_cast<int64_t>(n);
}

int32_t slang_rt_os_setsockopt_int(int32_t fd, int32_t level, int32_t optname,
                                   int32_t val)
{
    const int lv = (level == 6) ? IPPROTO_TCP : SOL_SOCKET;
    int opt = SO_REUSEADDR;
    if (lv == IPPROTO_TCP && optname == 2)
        opt = TCP_NODELAY;
    else if (lv == SOL_SOCKET && optname == 3)
        opt = SO_REUSEPORT;
    return ::setsockopt(fd, lv, opt, &val, sizeof(val)) < 0 ? -errno : 0;
}

int32_t slang_rt_os_getsockname_port_v4(int32_t fd)
{
    struct sockaddr_in addr {};
    socklen_t len = sizeof(addr);
    if (::getsockname(fd, reinterpret_cast<struct sockaddr*>(&addr), &len) < 0)
        return -errno;
    return static_cast<int32_t>(ntohs(addr.sin_port));
}

int32_t slang_rt_poll_wait(int32_t fd, int32_t events, int32_t timeout_ms)
{
    const int ep = ::epoll_create1(EPOLL_CLOEXEC);
    if (ep < 0)
        return -errno;
    struct epoll_event ev {};
    if ((events & 1) != 0)
        ev.events |= EPOLLIN;
    if ((events & 2) != 0)
        ev.events |= EPOLLOUT;
    ev.data.fd = fd;
    if (::epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev) < 0) {
        const int err = errno;
        ::close(ep);
        return -err;
    }
    struct epoll_event out {};
    int rc = 0;
    do {
        rc = ::epoll_wait(ep, &out, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);
    const int err = errno;
    ::close(ep);
    if (rc < 0)
        return -err;
    if (rc == 0)
        return 0;
    int32_t mask = 0;
    if ((out.events & EPOLLIN) != 0)
        mask |= 1;
    if ((out.events & EPOLLOUT) != 0)
        mask |= 2;
    if ((out.events & (EPOLLERR | EPOLLHUP)) != 0)
        mask |= 4;
    return mask;
}

} // extern "C"
/// @endcond
