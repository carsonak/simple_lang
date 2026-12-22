/// @file
/// @brief `std.time.sleep`: waiting for the time alone.
#ifndef SLANG_RUNTIME_CORO_SLEEP_HPP
#define SLANG_RUNTIME_CORO_SLEEP_HPP

#include "timer_heap.hpp"
#include "wait_operation.hpp"

#include <cstdint>

namespace slang::rt {

/// @brief The time that lies @p duration_ns ahead.
/// @param duration_ns Nanoseconds; below 0 counts as 0.
/// @return Time by sync::now_ns(), or kNever when it is too far away to be told.
[[nodiscard]] std::int64_t deadline_after(std::int64_t duration_ns) noexcept;

/// @brief `time.sleep(d)`
class SleepOperation : public WaitOperation {
public:
    using WaitOperation::WaitOperation;
    static constexpr WaitKind kKind = WaitKind::Time; ///< for reports
    /// @brief Starts to sleep.
    /// @param duration_ns How long; nothing is waited for when it is not above 0.
    /// @return Whether the caller has to stop.
    [[nodiscard]] bool start(std::int64_t duration_ns);
    /// @brief Ends sleeping.
    /// @param out Unused.
    /// @return False when cancelled.
    [[nodiscard]] bool finish(Nothing& out);

private:
    WaitNode timer_; // its record is set once it was started
};

/// @brief The same for a thread that cannot stop its function. It needs no scheduler.
/// @param duration_ns How long.
void sleep_in_thread(std::int64_t duration_ns);

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_SLEEP_HPP
