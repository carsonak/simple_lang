/// @file
/// @brief `select`: waiting for the first of several sends and receives.
///
/// All arms share one WaitRecord, so exactly one of them ends the wait. While it looks at
/// the channels it holds the locks of all of them, taken in the order of their addresses,
/// so that two `select` on the same channels cannot block each other.
#ifndef SLANG_RUNTIME_CORO_SELECT_HPP
#define SLANG_RUNTIME_CORO_SELECT_HPP

#include "channel.hpp"
#include "wait_operation.hpp"
#include "wait_record.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief One arm. Compiled code keeps an array of them in its frame and sets
///        `node.value`, `channel` and `is_send`; coroutine_layout.h names their places.
struct SelectArm {
    WaitNode node;                ///< in a list of the channel while the `select` waits
    Channel* channel = nullptr;   ///< where it sends to or receives from
    std::uint32_t is_send = 0;    ///< 0: receives
    std::uint32_t lock_order = 0; ///< at place i: the arm whose channel is locked i-th
};

/// @brief One `select`. See the head of this file.
class SelectOperation : public WaitOperation {
public:
    using WaitOperation::WaitOperation;
    static constexpr WaitKind kKind = WaitKind::Select; ///< for reports

    /// @brief Starts waiting for the first arm.
    /// @param arms Array that lives as long as the operation.
    /// @param count Its length.
    /// @param has_default 1 when it must not wait.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(SelectArm* arms, std::uint32_t count,
                             std::int32_t has_default);

    /// @brief Ends the wait of the other arms. Stops the program when the chosen one sent
    ///        on a closed channel.
    /// @param chosen Number of the arm, or -1 for the default.
    /// @return False when cancelled.
    [[nodiscard]] bool finish(std::int32_t& chosen);

private:
    void lock_all();
    void unlock_all();
    [[nodiscard]] Channel::Attempt try_arms();

    SelectArm* arms_ = nullptr;
    std::uint32_t count_ = 0;
    bool has_stopped_ = false;
    std::int32_t chosen_ = -1;
};

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_SELECT_HPP
