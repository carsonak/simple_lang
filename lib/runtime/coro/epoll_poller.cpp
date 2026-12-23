/// @file
/// @brief The Poller for Linux: one `epoll` descriptor, and an `eventfd` for wake().

#include "poller.hpp"

#include "sync_layer.hpp"
#include "timer_heap.hpp"

#include "slang/runtime/rt_panic.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <ctime>
#include <string>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <system_error>
#include <unistd.h>

namespace slang::rt {

namespace {

constexpr std::int64_t kNanosPerSecond = 1'000'000'000;
constexpr std::int64_t kNanosPerMilli = 1'000'000;

[[noreturn]] void stop_program(const char* what)
{
    const std::string reason = std::string("the system cannot watch descriptors: ") +
                               what + ": " + std::generic_category().message(errno);
    slang_rt_panic("RT0003", reason.c_str());
    std::abort(); // not reached
}

/// @brief epoll_wait() with a time in nanoseconds where the kernel can do it (5.11).
/// @param epoll The epoll descriptor.
/// @param events Where events go.
/// @param timeout_ns How long at most; below 0 for no limit.
/// @return As epoll_wait().
int wait_for_events(int epoll, std::span<epoll_event> events, std::int64_t timeout_ns)
{
    const auto count = static_cast<int>(events.size());
#ifdef SYS_epoll_pwait2
    static sync::Atomic<bool> is_missing{false};
    if (timeout_ns > 0 && !is_missing.load(std::memory_order_relaxed)) {
        const timespec timeout{.tv_sec = timeout_ns / kNanosPerSecond,
                               .tv_nsec = timeout_ns % kNanosPerSecond};
        const long result = ::syscall(SYS_epoll_pwait2, epoll, events.data(), count,
                                      &timeout, nullptr, std::size_t{0});
        if (result >= 0 || (errno != ENOSYS && errno != EPERM))
            return static_cast<int>(result);
        is_missing.store(true, std::memory_order_relaxed);
    }
#endif
    // Rounded up, or the caller would come back just before the time and spin.
    constexpr std::int64_t kLongest = 86'400'000; // a day; the caller sleeps again
    const std::int64_t timeout_ms =
        timeout_ns < 0
            ? -1
            : std::min(kLongest, timeout_ns / kNanosPerMilli +
                                     (timeout_ns % kNanosPerMilli != 0 ? 1 : 0));
    return ::epoll_wait(epoll, events.data(), count, static_cast<int>(timeout_ms));
}

} // namespace

/// @brief The descriptors of the system behind a Poller.
struct Poller::System {
    int epoll = -1;      ///< Of `epoll_create1`.
    int wake_event = -1; ///< An `eventfd`, which wake() makes ready.

    /// @brief Moves what the kernel says to where the caller wants it.
    /// @param events Of the caller.
    /// @param timeout_ns How long to sleep at most; 0 for not at all, below 0 forever.
    /// @param was_woken Set when wake() was called.
    /// @return How many events there are.
    [[nodiscard]] std::size_t collect(std::span<PollEvent> events, std::int64_t timeout_ns,
                                      bool& was_woken) const
    {
        std::array<epoll_event, 64> raw{};
        const std::span<epoll_event> room =
            std::span(raw).first(std::min(raw.size(), events.size()));
        const int count = wait_for_events(epoll, room, timeout_ns);
        if (count < 0) {
            if (errno != EINTR) // else a signal: the caller looks at the time again
                stop_program("epoll_wait");
            return 0;
        }
        std::size_t filled = 0;
        for (const epoll_event& event : room.first(static_cast<std::size_t>(count))) {
            if (event.data.ptr == nullptr) {
                was_woken = true;
                continue;
            }
            const bool has_ended = (event.events & (EPOLLERR | EPOLLHUP)) != 0;
            events[filled++] = {
                .descriptor = static_cast<Descriptor*>(event.data.ptr),
                .can_read = has_ended || (event.events & (EPOLLIN | EPOLLRDHUP)) != 0,
                .can_write = has_ended || (event.events & EPOLLOUT) != 0};
        }
        return filled;
    }
};

Poller::Poller() : system_(std::make_unique<System>())
{
    system_->epoll = ::epoll_create1(EPOLL_CLOEXEC);
    if (system_->epoll < 0)
        stop_program("epoll_create1");
    system_->wake_event = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (system_->wake_event < 0)
        stop_program("eventfd");
    // Reported again and again until sleep() has read it, so that look() cannot use it up.
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.ptr = nullptr;
    if (::epoll_ctl(system_->epoll, EPOLL_CTL_ADD, system_->wake_event, &event) != 0)
        stop_program("epoll_ctl");
}

Poller::~Poller()
{
    ::close(system_->wake_event);
    ::close(system_->epoll);
}

int Poller::watch(int fd, Descriptor& descriptor)
{
    epoll_event event{};
    event.events = EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET;
    event.data.ptr = &descriptor;
    return ::epoll_ctl(system_->epoll, EPOLL_CTL_ADD, fd, &event) == 0 ? 0 : errno;
}

void Poller::forget(int fd)
{
    epoll_event ignored{}; // needed by kernels before 2.6.9 only, but may not be null there
    (void)::epoll_ctl(system_->epoll, EPOLL_CTL_DEL, fd, &ignored);
}

std::size_t Poller::sleep(std::int64_t deadline_ns, std::span<PollEvent> events)
{
    const std::int64_t timeout =
        deadline_ns == kNever ? -1
                              : std::max<std::int64_t>(deadline_ns - sync::now_ns(), 0);
    bool was_woken = false;
    const std::size_t count = system_->collect(events, timeout, was_woken);
    if (was_woken) {
        std::uint64_t ignored = 0;
        (void)!::read(system_->wake_event, &ignored, sizeof ignored);
    }
    return count;
}

std::size_t Poller::look(std::span<PollEvent> events)
{
    bool is_for_the_watcher = false;
    return system_->collect(events, 0, is_for_the_watcher);
}

void Poller::wake()
{
    const std::uint64_t one = 1;
    (void)!::write(system_->wake_event, &one, sizeof one);
}

} // namespace slang::rt
