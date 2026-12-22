/// @file
/// @brief `std.sync.RwLock`: several readers, or one writer.
///
/// First come, first served: a reader that comes after a waiting writer waits behind it,
/// so a steady stream of readers cannot keep writers out. Whoever gives the lock back
/// passes it on: to the next writer, or to all readers up to the next writer.
///
/// A coroutine that reads must not lock again before it has finished: with a writer
/// waiting in between it would wait for itself. A writer that locks again is found.
#ifndef SLANG_RUNTIME_CORO_RW_LOCK_HPP
#define SLANG_RUNTIME_CORO_RW_LOCK_HPP

#include "lock_order.hpp"
#include "lock_owner.hpp"
#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief What somebody wants the lock for. Kept in WaitNode::index while waiting.
enum class Access : std::uint32_t { Read, Write };

/// @brief One lock. See the head of this file.
class RwLock {
public:
    /// @brief Takes it, or waits for it.
    /// @param node Node in no list, with its Access in `index` and its lock_owner.
    /// @return Whether the caller has it now; else @p node is linked.
    [[nodiscard]] bool acquire_or_link(WaitNode& node) SLANG_EXCLUDES(lock_);
    /// @brief Takes a waiter out whose operation was cancelled, and lets in those that
    ///        only it kept waiting.
    /// @param node Node given to acquire_or_link().
    void unlink(WaitNode& node) SLANG_EXCLUDES(lock_);
    /// @brief Takes it when that needs no waiting.
    /// @param access What for.
    /// @return Whether the caller has it now.
    [[nodiscard]] bool try_acquire(Access access) SLANG_EXCLUDES(lock_);
    /// @brief Gives it back.
    /// @param access What it was taken for.
    void release(Access access) SLANG_EXCLUDES(lock_);
    /// @brief The coroutine that writes, for reports.
    /// @return A reference to no task when nobody writes, or a thread does.
    [[nodiscard]] TaskReference writing_task() const SLANG_EXCLUDES(lock_)
    {
        const sync::LockScope scope(lock_);
        return task_of(writer_);
    }

private:
    [[nodiscard]] bool is_free_for(Access access) const SLANG_REQUIRES(lock_)
    {
        return !has_writer_ && (access == Access::Read || readers_ == 0);
    }
    void take(Access access, LockOwner owner) SLANG_REQUIRES(lock_);
    /// Lets in from the front of the list whoever fits. Every change that can make room
    /// ends with this.
    [[nodiscard]] WaitNode* admit_waiters() SLANG_REQUIRES(lock_);

    mutable sync::Lock lock_;
    std::uint32_t readers_ SLANG_GUARDED_BY(lock_) = 0;
    bool has_writer_ SLANG_GUARDED_BY(lock_) = false;
    LockOwner writer_ SLANG_GUARDED_BY(lock_) = nullptr;
    WaitList waiters_ SLANG_GUARDED_BY(lock_);
};

/// @brief `l.read()` and `l.write()`
/// @tparam kAccess Which of the two.
template <Access kAccess>
class RwLockOperation : public WaitOperation {
public:
    using WaitOperation::WaitOperation;
    static constexpr WaitKind kKind = WaitKind::RwLock; ///< for reports
    /// @brief Starts waiting for the lock.
    /// @param lock Lock that the caller keeps alive.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(RwLock* lock)
    {
        if (was_cancelled_before())
            return false;
        rw_lock_ = lock;
        node_.record = &record_;
        node_.lock_owner = current_lock_owner();
        node_.index = static_cast<std::uint32_t>(kAccess);
        return !lock->acquire_or_link(node_) && stop_until_woken();
    }
    /// @brief Ends waiting; the caller has the lock unless it was cancelled.
    /// @return False when cancelled.
    [[nodiscard]] bool finish(Nothing& /*out*/)
    {
        if (was_cancelled() && rw_lock_ != nullptr)
            rw_lock_->unlink(node_);
        const bool has_it = end();
        if constexpr (kChecksLockOrder)
            if (has_it)
                check_lock_order(rw_lock_, place());
        return has_it;
    }

private:
    RwLock* rw_lock_ = nullptr;
    WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_RW_LOCK_HPP
