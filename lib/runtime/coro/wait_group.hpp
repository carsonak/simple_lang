/// @file
/// @brief `std.sync.WaitGroup`: waiting until a count is back at 0.
#ifndef SLANG_RUNTIME_CORO_WAIT_GROUP_HPP
#define SLANG_RUNTIME_CORO_WAIT_GROUP_HPP

#include "sync_layer.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief A count, and who waits for its end.
class WaitGroup {
public:
    /// @brief Changes the count, and wakes all waiters when it comes to 0. Stops the
    ///        program when it would fall below.
    /// @param change What to add.
    void add(std::int64_t change) SLANG_EXCLUDES(lock_);
    /// @brief Waits unless the count is 0.
    /// @param node Node in no list.
    /// @return Whether the count is 0; else @p node is linked.
    [[nodiscard]] bool is_zero_or_link(WaitNode& node) SLANG_EXCLUDES(lock_);
    /// @brief Takes a waiter out whose operation was cancelled.
    /// @param node Node given to is_zero_or_link().
    void unlink(WaitNode& node) SLANG_EXCLUDES(lock_);

private:
    sync::Lock lock_;
    std::int64_t count_ SLANG_GUARDED_BY(lock_) = 0;
    WaitList waiters_ SLANG_GUARDED_BY(lock_); // empty while the count is 0
};

/// @brief `group.wait_all()`
class WaitGroupOperation : public WaitOperation {
public:
    static constexpr WaitKind kKind = WaitKind::WaitGroup; ///< for reports
    using WaitOperation::WaitOperation;
    /// @brief Starts waiting for the count to be 0.
    /// @param group Group that the caller keeps alive.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(WaitGroup* group);
    /// @brief Ends waiting.
    /// @param out Unused.
    /// @return False when cancelled.
    [[nodiscard]] bool finish(Nothing& out);

private:
    WaitGroup* group_ = nullptr;
    WaitNode node_;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_WAIT_GROUP_HPP
