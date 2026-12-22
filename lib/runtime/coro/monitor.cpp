/// @file
/// @brief The monitor's loop.

#include "monitor.hpp"

#include "race_view.hpp"
#include "scheduler.hpp"
#include "worker.hpp"
#include "worker_pool.hpp"

#include <cstddef>

namespace slang::rt {

void Monitor::start_thread()
{
    // Its loop needs very little stack. Without the thread the program still works, only
    // long turns are not cut short; so a failure is no reason to stop it.
    constexpr std::size_t kStackBytes = std::size_t{128} * 1024;
    has_thread_ = thread_.start([](void* self) { static_cast<Monitor*>(self)->run(); },
                                this, kStackBytes);
}

void Monitor::stop()
{
    if (!has_thread_)
        return;
    is_stopping_.store(true);
    signal_.wake();
    thread_.join();
    has_thread_ = false;
}

void Monitor::run()
{
    const Hidden from_race_detector;
    WorkerPool& pool = scheduler_.pool();
    while (!is_stopping_.load()) {
        std::size_t newly_stuck = 0;
        pool.for_each_worker(
            [&](Worker& worker) { newly_stuck += worker.look_at_turn() ? 1 : 0; });
        for (; newly_stuck > 0; --newly_stuck)
            pool.add_place();
        scheduler_.look_outside();
        pool.sleep_until_somebody_runs(signal_);
        if (!is_stopping_.load())
            signal_.sleep_until(sync::now_ns() + kPeriodNs);
    }
}

} // namespace slang::rt
