/// @file
/// @brief `std.sync.Mutex`: one coroutine at a time.
///
/// Whoever gives the mutex back hands it to the one that waits longest, which owns it
/// before it even runs. So nobody waits forever, and a waiter never wakes for nothing.
///
/// Rejected for now: letting a running coroutine take it before the woken one. That gives
/// more turns a second when many fight for one mutex, and needs a rule against starving.
/// To be decided by measuring.
#ifndef SLANG_RUNTIME_CORO_MUTEX_HPP
#define SLANG_RUNTIME_CORO_MUTEX_HPP

#include "lock_owner.hpp"
#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

namespace slang::rt {

/// @brief The lock of the language, not one of the runtime. See the head of this file.
class Mutex {
public:
    /// @brief Takes it when it is free.
    /// @return Whether the caller has it now.
    [[nodiscard]] bool try_acquire() SLANG_EXCLUDES(lock_);
    /// @brief Takes it, or waits for it.
    /// @param node Node in no list, with its lock_owner.
    /// @return Whether the caller has it now; else @p node is linked.
    [[nodiscard]] bool acquire_or_link(WaitNode& node) SLANG_EXCLUDES(lock_);
    /// @brief Takes a waiter out whose operation was cancelled.
    /// @param node Node given to acquire_or_link().
    void unlink(WaitNode& node) SLANG_EXCLUDES(lock_);
    /// @brief Hands it to the next one, or leaves it free.
    void release() SLANG_EXCLUDES(lock_);
    /// @brief The coroutine that has it, for reports.
    /// @return A reference to no task when it is free, or a thread has it.
    [[nodiscard]] TaskReference holding_task() const SLANG_EXCLUDES(lock_)
    {
        const sync::LockScope scope(lock_);
        return task_of(owner_);
    }

private:
    mutable sync::Lock lock_;
    bool is_held_ SLANG_GUARDED_BY(lock_) = false;
    LockOwner owner_ SLANG_GUARDED_BY(lock_) = nullptr;
    WaitList waiters_ SLANG_GUARDED_BY(lock_);
};

/// @brief `m.lock()`
class LockOperation : public WaitOperation {
public:
    using WaitOperation::WaitOperation;
    static constexpr WaitKind kKind = WaitKind::Mutex; ///< for reports
    /// @brief Starts waiting for the mutex.
    /// @param mutex Mutex that the caller keeps alive.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(Mutex* mutex);
    /// @brief Ends waiting; the caller has the mutex unless it was cancelled.
    /// @param out Unused.
    /// @return False when cancelled.
    [[nodiscard]] bool finish(Nothing& out);

private:
    Mutex* mutex_ = nullptr;
    WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_MUTEX_HPP
