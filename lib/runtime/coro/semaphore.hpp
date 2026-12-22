/// @file
/// @brief `std.sync.Semaphore`: a number of permits, given out first come first served.
///
/// A permit that is given back goes straight to the one that waits longest.
#ifndef SLANG_RUNTIME_CORO_SEMAPHORE_HPP
#define SLANG_RUNTIME_CORO_SEMAPHORE_HPP

#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief Permits. See the head of this file.
class Semaphore {
public:
    /// @brief A semaphore with free permits.
    /// @param permits How many; below 0 counts as 0.
    explicit Semaphore(std::int64_t permits) noexcept : permits_(permits > 0 ? permits : 0)
    {
    }

    /// @brief Takes a permit if there is one.
    /// @return Whether the caller has it now.
    [[nodiscard]] bool try_acquire() SLANG_EXCLUDES(lock_);
    /// @brief Takes a permit, or waits for one.
    /// @param node Node in no list.
    /// @return Whether the caller has it now; else @p node is linked.
    [[nodiscard]] bool acquire_or_link(WaitNode& node) SLANG_EXCLUDES(lock_);
    /// @brief Takes a waiter out whose operation was cancelled.
    /// @param node Node given to acquire_or_link().
    void unlink(WaitNode& node) SLANG_EXCLUDES(lock_);
    /// @brief Gives a permit back.
    void release() SLANG_EXCLUDES(lock_);

private:
    sync::Lock lock_;
    std::int64_t permits_ SLANG_GUARDED_BY(lock_); // above 0 only when nobody waits
    WaitList waiters_ SLANG_GUARDED_BY(lock_);
};

/// @brief `s.acquire()`
class AcquireOperation : public WaitOperation {
public:
    using WaitOperation::WaitOperation;
    static constexpr WaitKind kKind = WaitKind::Semaphore; ///< for reports
    /// @brief Starts waiting for a permit.
    /// @param semaphore Semaphore that the caller keeps alive.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(Semaphore* semaphore);
    /// @brief Ends waiting; the caller has a permit unless it was cancelled.
    /// @param out Unused.
    /// @return False when cancelled.
    [[nodiscard]] bool finish(Nothing& out);

private:
    Semaphore* semaphore_ = nullptr;
    WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_SEMAPHORE_HPP
