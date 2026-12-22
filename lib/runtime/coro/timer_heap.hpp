/// @file
/// @brief Waits that end at a certain time.
///
/// Purpose: a set of deadlines that gives the earliest one quickly, and from which a
/// deadline can be taken out again, because most timeouts never come to pass.
///
/// A heap with four children each: half as deep as a binary one, and the deadlines that
/// are compared lie side by side. The entries repeat the deadline, so comparing does not
/// touch the nodes, which lie in the frames of their coroutines.
///
/// Rejected: a wheel of slots. It rounds deadlines or needs several levels, and pays off
/// only with many more timers than a heap handles well.
#ifndef SLANG_RUNTIME_CORO_TIMER_HEAP_HPP
#define SLANG_RUNTIME_CORO_TIMER_HEAP_HPP

#include "sync_layer.hpp"
#include "wait_record.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace slang::rt {

/// A deadline that never comes.
inline constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::max();

/// @brief One deadline, in the frame of whoever waits for it.
struct TimerNode {
    WaitNode wait;                  ///< record and index; its list links are not used
    std::int64_t deadline_ns = 0;   ///< by sync::now_ns()
    std::uint32_t heap = 0;         ///< which one it is in; set by OutsideEvents
    std::size_t position = 0;       ///< in the heap, while wait.is_linked; its lock guards it
};

/// @brief Deadlines, earliest first. See the head of this file.
class alignas(64) TimerHeap {
public:
    TimerHeap() = default;
    TimerHeap(const TimerHeap&) = delete;
    TimerHeap& operator=(const TimerHeap&) = delete;
    ~TimerHeap();

    /// @brief Adds a deadline.
    /// @param node Node in no heap, with record and deadline.
    void add(TimerNode& node) SLANG_EXCLUDES(lock_);

    /// @brief Takes a deadline out, if it is still in.
    /// @param node Node of this heap or of none.
    void remove(TimerNode& node) SLANG_EXCLUDES(lock_);

    /// @brief Ends the waits whose time has come.
    /// @param now_ns The present time.
    /// @param chain Where the waiters are added, earliest first, linked by
    ///        WaitNode::next, for wake_all().
    /// @return Where the next one is to be added.
    WaitNode** claim_due(std::int64_t now_ns, WaitNode** chain) SLANG_EXCLUDES(lock_);

    /// @brief The earliest deadline, without taking the lock.
    ///
    /// Sequentially consistent with add(), as going to sleep needs.
    /// @return kNever when there is none. May belong to a wait that ended otherwise.
    [[nodiscard]] std::int64_t earliest() const noexcept { return earliest_.load(); }

private:
    struct Entry {
        std::int64_t deadline_ns;
        TimerNode* node;
    };
    static constexpr std::size_t kChildren = 4;

    void place(Entry entry, std::size_t position) SLANG_REQUIRES(lock_);
    void move_up(Entry entry, std::size_t position) SLANG_REQUIRES(lock_);
    void move_down(Entry entry, std::size_t position) SLANG_REQUIRES(lock_);
    void take_out(std::size_t position) SLANG_REQUIRES(lock_);
    void publish_earliest() SLANG_REQUIRES(lock_);

    sync::Lock lock_;
    std::vector<Entry> entries_ SLANG_GUARDED_BY(lock_);
    sync::Atomic<std::int64_t> earliest_{kNever}; // changed under the lock
};

/// @brief Lets the wait of @p node end at its deadline. Defined by the scheduler.
/// @param node Node in no heap, with record and deadline.
void start_timer(TimerNode& node);
/// @brief Takes a deadline back, so that nobody reaches @p node any more.
/// @param node Node given to start_timer(), whether its time has come or not.
void stop_timer(TimerNode& node);

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_TIMER_HEAP_HPP
