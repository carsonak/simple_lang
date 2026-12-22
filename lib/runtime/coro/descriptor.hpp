/// @file
/// @brief Pipes, sockets and other descriptors that a coroutine can wait for.
///
/// How reading works, and writing in the same way:
///
///     const seen = descriptor.changes(Side::Read);   // 1
///     try to read without blocking; done unless there is nothing now
///     wait until changes(Side::Read) != seen;        // 2
///     try again
///
/// The system tells of a change only once. One that comes between 1 and 2 makes the
/// numbers differ, so the wait ends at once. Therefore no change is missed, several
/// coroutines may read from the same descriptor, and an event too many only costs a try.
///
/// Rejected: a flag "is ready". With several waiters one could take the flag while
/// another one still needs it, and clearing it costs a system call more for each wait.
#ifndef SLANG_RUNTIME_CORO_DESCRIPTOR_HPP
#define SLANG_RUNTIME_CORO_DESCRIPTOR_HPP

#include "poller.hpp"
#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <vector>

namespace slang::rt {

/// @brief What somebody wants to do with a descriptor.
enum class Side : std::uint8_t { Read, Write };

/// @brief A watched descriptor. Never freed while the program runs, only used again, since
///        an event for it may still be on its way.
class Descriptor {
public:
    /// @brief The system's number.
    /// @return As given to WatchedDescriptors::open().
    [[nodiscard]] int fd() const noexcept { return fd_; }

    /// @brief How often something has changed.
    /// @param side Reading or writing.
    /// @return A number to give to wait_or_link(), taken before trying.
    [[nodiscard]] std::uint32_t changes(Side side) const noexcept
    {
        return sides_[index(side)].changes.load();
    }

    /// @brief Waits for a change after @p seen.
    /// @param side Reading or writing.
    /// @param seen What changes() gave before the try.
    /// @param node Node in no list.
    /// @return Whether there was one already; else @p node is linked.
    [[nodiscard]] bool has_changed_or_link(Side side, std::uint32_t seen, WaitNode& node)
        SLANG_EXCLUDES(lock_);
    /// @brief Takes a waiter out whose operation was cancelled.
    /// @param side As given to has_changed_or_link().
    /// @param node The same.
    void unlink(Side side, WaitNode& node) SLANG_EXCLUDES(lock_);

    /// @brief Ends the waits on one side, so that everybody tries again.
    /// @param side Reading or writing.
    /// @param chain Where the waiters are added, for wake_all().
    /// @return Where the next one is to be added.
    WaitNode** claim_waiters(Side side, WaitNode** chain) SLANG_EXCLUDES(lock_);
    /// @brief Whether somebody waits for a change.
    /// @return True for either side.
    [[nodiscard]] bool does_anybody_wait() SLANG_EXCLUDES(lock_);

private:
    friend class WatchedDescriptors;

    struct SideState {
        sync::Atomic<std::uint32_t> changes{0}; // changed under the lock
        WaitList waiters;
    };
    static constexpr std::size_t index(Side side) noexcept
    {
        return static_cast<std::size_t>(side);
    }

    sync::Lock lock_;
    std::array<SideState, 2> sides_; // the lists only under the lock
    int fd_ = -1;                    // changed only while nobody uses it
};

/// @brief All descriptors that the program has open for waiting.
class WatchedDescriptors {
public:
    /// @brief Starts to watch a descriptor.
    /// @param poller The program's.
    /// @param fd Descriptor of the system, set to not block.
    /// @param error Set to the system's error number, or to 0.
    /// @return Null when the system cannot watch it.
    [[nodiscard]] Descriptor* open(Poller& poller, int fd, int& error) SLANG_EXCLUDES(lock_);
    /// @brief Stops watching. The caller closes the descriptor itself, afterwards.
    /// @param poller The program's.
    /// @param descriptor Descriptor that nobody uses any more.
    void close(Poller& poller, Descriptor& descriptor) SLANG_EXCLUDES(lock_);
    /// @brief Whether there are any.
    /// @return True while at least one is open.
    [[nodiscard]] bool any() const noexcept { return open_count_.load() > 0; }
    /// @brief Whether somebody waits for one of them.
    /// @return False when all are only open.
    [[nodiscard]] bool does_anybody_wait() SLANG_EXCLUDES(lock_);

private:
    sync::Lock lock_;
    std::deque<Descriptor> all_ SLANG_GUARDED_BY(lock_); // which never moves them
    std::vector<Descriptor*> free_ SLANG_GUARDED_BY(lock_);
    sync::Atomic<std::uint32_t> open_count_{0};
};

/// @brief Waits until it is worth to try again.
class ReadinessOperation : public WaitOperation {
public:
    using WaitOperation::WaitOperation;
    static constexpr WaitKind kKind = WaitKind::Descriptor; ///< for reports
    /// @brief Starts to wait.
    /// @param descriptor Descriptor that stays open meanwhile.
    /// @param side Reading or writing.
    /// @param seen What Descriptor::changes() gave before the try.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(Descriptor* descriptor, Side side, std::uint32_t seen);
    /// @brief Ends waiting.
    /// @param out Unused.
    /// @return False when cancelled.
    [[nodiscard]] bool finish(Nothing& out);

private:
    Descriptor* descriptor_ = nullptr;
    WaitNode node_;
    Side side_ = Side::Read;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_DESCRIPTOR_HPP
