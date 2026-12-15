/// @file
/// @brief Sockets and the `epoll` poller.

#ifndef SLANG_RUNTIME_RT_NET_POLL_H
#define SLANG_RUNTIME_RT_NET_POLL_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Creates a non-blocking, close-on-exec socket.
/// @param domain Address family (`1` = IPv4 `AF_INET`, `2` = IPv6 `AF_INET6`).
/// @param type Socket kind (`1` = `SOCK_STREAM`, `2` = `SOCK_DGRAM`).
/// @param proto Protocol (`0` for default).
/// @return Non-negative socket fd on success, or `-errno` on failure.
int32_t slang_rt_os_socket(int32_t domain, int32_t type, int32_t proto);

/// @brief Binds socket @p fd to an IPv4 address (network byte order) and host-order @p port.
/// @param fd Socket file descriptor.
/// @param ip_be IPv4 address in network byte order (`0` = `INADDR_ANY`).
/// @param port Port in host byte order (`0` = ephemeral).
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_bind_v4(int32_t fd, uint32_t ip_be, uint16_t port);

/// @brief Marks stream socket @p fd as passive listener with @p backlog.
/// @param fd Socket file descriptor.
/// @param backlog Listen backlog.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_listen(int32_t fd, int32_t backlog);

/// @brief Accepts a pending connection on @p fd (returned non-blocking + CLOEXEC).
/// @param fd Listening socket fd.
/// @param out_ip_be Optional output for peer IPv4 address in network byte order.
/// @param out_port Optional output for peer port in host byte order.
/// @return Accepted client fd on success, or `-errno` (e.g. `-EAGAIN`) on failure.
int32_t slang_rt_os_accept(int32_t fd, uint32_t* out_ip_be,
                           uint16_t* out_port);

/// @brief Initiates a non-blocking IPv4 connection on @p fd.
/// @param fd Socket file descriptor.
/// @param ip_be Target IPv4 address in network byte order.
/// @param port Target port in host byte order.
/// @return `0` on immediate connect, or `-errno` (e.g. `-EINPROGRESS`) on pending/failure.
int32_t slang_rt_os_connect_v4(int32_t fd, uint32_t ip_be, uint16_t port);

/// @brief Sends a UDP datagram to an IPv4 peer.
/// @param fd Socket file descriptor.
/// @param buf Payload bytes.
/// @param len Payload length.
/// @param ip_be Target IPv4 address in network byte order.
/// @param port Target port in host byte order.
/// @return Bytes sent on success, or `-errno` on failure.
int64_t slang_rt_os_sendto_v4(int32_t fd, const uint8_t* buf, int64_t len,
                              uint32_t ip_be, uint16_t port);

/// @brief Receives a UDP datagram and records the peer IPv4 endpoint.
/// @param fd Socket file descriptor.
/// @param buf Destination buffer.
/// @param len Buffer capacity.
/// @param out_ip_be Optional output for peer IPv4 address in network byte order.
/// @param out_port Optional output for peer port in host byte order.
/// @return Bytes received on success, or `-errno` on failure.
int64_t slang_rt_os_recvfrom_v4(int32_t fd, uint8_t* buf, int64_t len,
                                uint32_t* out_ip_be, uint16_t* out_port);

/// @brief Sets an integer socket option (`SO_REUSEADDR`, `TCP_NODELAY`, etc.).
/// @param fd Socket file descriptor.
/// @param level Protocol level (`1` = `SOL_SOCKET`, `6` = `IPPROTO_TCP`).
/// @param optname Option constant (`1` = `SO_REUSEADDR`, `2` = `TCP_NODELAY`).
/// @param val Integer option value.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_setsockopt_int(int32_t fd, int32_t level, int32_t optname,
                                   int32_t val);

/// @brief Queries the bound local IPv4 port (useful after binding port `0`).
/// @param fd Socket file descriptor.
/// @return Bound port in host byte order, or `-errno` on failure.
int32_t slang_rt_os_getsockname_port_v4(int32_t fd);

/// @brief Waits for I/O readiness on @p fd using Linux `epoll`.
/// @param fd File or socket descriptor.
/// @param events Requested mask (`1` = readable `EPOLLIN`, `2` = writable `EPOLLOUT`).
/// @param timeout_ms Timeout in milliseconds (`-1` = infinite, `0` = immediate poll).
/// @return Ready bitmask (`1` = readable, `2` = writable, `4` = err/hup), `0` on timeout, or `-errno`.
int32_t slang_rt_poll_wait(int32_t fd, int32_t events, int32_t timeout_ms);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_NET_POLL_H
