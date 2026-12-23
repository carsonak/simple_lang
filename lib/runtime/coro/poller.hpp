/// @file
/// @brief Asking the system which descriptors are ready, and sleeping until one is.
///
/// Purpose: the only thing that the runtime needs from `epoll` or its counterpart on
/// another system. epoll_poller.cpp implements it for Linux. The simulated tests have an
/// implementation of their own, in which the scenario says when a descriptor gets ready.
///
/// What an implementation has to keep:
///  - An event may come too often or too late, never not at all. Whoever is woken tries
///    again, so an event for a descriptor that was closed meanwhile does no harm.
///  - wake() is remembered until sleep() has returned because of it. A look() on another
///    thread must not use it up.
#ifndef SLANG_RUNTIME_CORO_POLLER_HPP
#define SLANG_RUNTIME_CORO_POLLER_HPP

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace slang::rt {

class Descriptor;

/// @brief One descriptor on which something has changed.
struct PollEvent {
    Descriptor* descriptor = nullptr; ///< what watch() was given
    bool can_read = false;  ///< or it has ended, or failed
    bool can_write = false; ///< the same
};

/// @brief The system's list of watched descriptors. See the head of this file.
class Poller {
public:
    /// @brief Asks the system for nothing yet.
    Poller();
    ~Poller();
    Poller(const Poller&) = delete;
    Poller& operator=(const Poller&) = delete;

    /// @brief Starts to watch a descriptor. Any thread, also while another one sleeps.
    ///
    /// An event comes for each change from not ready to ready, so try first and then wait.
    /// @param fd Descriptor of the system, set to not block.
    /// @param descriptor Given back in its events. Must live as long as the Poller.
    /// @return 0, or the system's error number, as for a file on a disk.
    [[nodiscard]] int watch(int fd, Descriptor& descriptor);
    /// @brief Stops watching. Call it before the descriptor is closed.
    /// @param fd Descriptor given to watch().
    void forget(int fd);

    /// @brief Sleeps until an event, wake(), or a time. For one thread at a time.
    /// @param deadline_ns Time by sync::now_ns(), or kNever.
    /// @param events Filled from the front.
    /// @return How many events there are; more may be left for the next call.
    [[nodiscard]] std::size_t sleep(std::int64_t deadline_ns, std::span<PollEvent> events);
    /// @brief Takes the events that are there now. Any thread.
    /// @param events Filled from the front.
    /// @return How many there are.
    [[nodiscard]] std::size_t look(std::span<PollEvent> events);
    /// @brief Ends the current or the next sleep(). Any thread.
    void wake();

private:
    struct System;
    const std::unique_ptr<System> system_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_POLLER_HPP
