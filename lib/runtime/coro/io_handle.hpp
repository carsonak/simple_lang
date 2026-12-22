/// @file
/// @brief One end of a pipe, a socket, or the like, as a program has it open.
///
/// It is given to the poller only when a coroutine waits for it the first time. Until
/// then, and in programs without coroutines, it is a descriptor like any other.
#ifndef SLANG_RUNTIME_CORO_IO_HANDLE_HPP
#define SLANG_RUNTIME_CORO_IO_HANDLE_HPP

#include "descriptor.hpp"
#include "sync_layer.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief An open descriptor that it owns. See the head of this file.
class IoHandle {
public:
    /// @brief Takes over a descriptor and makes it not block.
    /// @param fd Descriptor of the system.
    explicit IoHandle(int fd) noexcept;
    ~IoHandle();
    IoHandle(const IoHandle&) = delete;
    IoHandle& operator=(const IoHandle&) = delete;

    /// @brief The system's number.
    /// @return As given to the constructor.
    [[nodiscard]] int fd() const noexcept { return fd_; }

    /// @brief How often a side has changed; take it before trying.
    /// @param side Reading or writing.
    /// @return For ReadinessOperation::start().
    [[nodiscard]] std::uint32_t changes(Side side) const noexcept
    {
        // Before the first wait any number will do: opening makes the poller report
        // what is there already, so at worst there is one try for nothing.
        const Descriptor* const watched = watched_.load();
        return watched == nullptr ? 0 : watched->changes(side);
    }

    /// @brief The descriptor that the poller watches. Stops the program when the system
    ///        cannot watch any more of them.
    /// @return It stays valid until this handle is destroyed.
    [[nodiscard]] Descriptor& watched() SLANG_EXCLUDES(opening_);

    /// @brief Waits on a thread that cannot stop its function.
    /// @param side Reading or writing.
    void wait_in_thread(Side side) const;

private:
    const int fd_;
    sync::Lock opening_;
    sync::Atomic<Descriptor*> watched_{nullptr}; // set once, under the lock
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_IO_HANDLE_HPP
