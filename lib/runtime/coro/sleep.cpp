/// @file
/// @brief Sleeping with and without a coroutine.

#include "sleep.hpp"

namespace slang::rt {

std::int64_t deadline_after(std::int64_t duration_ns) noexcept
{
    const std::int64_t now = sync::now_ns();
    if (duration_ns <= 0)
        return now;
    return duration_ns < kNever - now ? now + duration_ns : kNever;
}

bool SleepOperation::start(std::int64_t duration_ns)
{
    if (was_cancelled_before() || duration_ns <= 0)
        return false;
    timer_.wait.record = &record_;
    timer_.deadline_ns = deadline_after(duration_ns);
    has_timer_ = true;
    start_timer(timer_);
    return stop_until_woken();
}

bool SleepOperation::finish(Nothing& /*out*/)
{
    if (was_cancelled() && has_timer_)
        stop_timer(timer_);
    return end();
}

void sleep_in_thread(std::int64_t duration_ns)
{
    if (duration_ns <= 0)
        return;
    const std::int64_t deadline = deadline_after(duration_ns);
    const BlockingScope makes_up_for_this_worker;
    sync::Signal nobody_wakes_it;
    (void)nobody_wakes_it.sleep_until(deadline);
}

} // namespace slang::rt
