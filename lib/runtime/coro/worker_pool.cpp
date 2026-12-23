/// @file
/// @brief Resting, waking and starting workers. The argument why no wakeup is lost is in
///        the header; the comments here name its steps.

#include "worker_pool.hpp"

#include "scheduler.hpp"
#include "worker.hpp"

#include "slang/runtime/rt_panic.h"

#include <algorithm>
#include <cassert>
#include <string>

namespace slang::rt {

using sync::LockScope;

WorkerPool::WorkerPool(Scheduler& scheduler, Limits limits)
    : scheduler_(scheduler), limits_(limits),
      free_places_(static_cast<std::int64_t>(limits.cores))
{
    assert(limits.cores > 0);
}

WorkerPool::~WorkerPool() { assert(is_stopping() && "stop() comes first"); }

Worker& WorkerPool::adopt_this_thread()
{
    take_place();
    const LockScope scope(lock_);
    workers_.push_back(std::make_unique<Worker>(scheduler_, workers_.size()));
    return *workers_.back();
}

void WorkerPool::take_place()
{
    free_places_.fetch_sub(1);
    // The monitor first announces its sleep and then looks at the places.
    if (sleeping_monitor_.load() == nullptr)
        return;
    if (sync::Signal* const monitor = sleeping_monitor_.exchange(nullptr))
        monitor->wake();
}

void WorkerPool::work_was_added()
{
    // The task is in its queue already, which is the first half of the argument.
    if (free_places_.load() <= 0 || searching_.load() > 0)
        return;
    const LockScope scope(lock_);
    if (free_places_.load() <= 0 || searching_.load() > 0 || is_stopping())
        return;
    take_place();
    searching_.fetch_add(1);
    if (sleepers_.empty()) {
        if (can_call_watcher()) {
            watcher_.load()->is_searching = true;
            call_watcher();
        } else {
            start_searching_worker();
        }
        return;
    }
    Worker& sleeper = *sleepers_.back();
    sleepers_.pop_back();
    sleeper.is_searching = true;
    sleeper.signal.wake();
}

void WorkerPool::rest(Worker& worker)
{
    bool watches = false;
    bool is_last = false;
    {
        const LockScope scope(lock_);
        // Free the place and stop searching first, look second.
        free_places_.fetch_add(1);
        if (worker.is_searching) {
            worker.is_searching = false;
            searching_.fetch_sub(1);
        }
        if (is_stopping() || worker.should_leave()) {
            take_place();
            return;
        }
        // Without a free place enough others run, and each looks before it sleeps.
        if (free_places_.load() > 0 && scheduler_.has_ready_tasks()) {
            take_place();
            worker.is_searching = true; // so that it wakes the next one if there is more
            searching_.fetch_add(1);
            return;
        }
        watches = lacks_watcher();
        if (!watches) {
            sleepers_.push_back(&worker);
        } else {
            watcher_.store(&worker);
            watcher_is_called_ = false;
        }
        is_last = count_awake() == 0;
    }
    if (is_last)
        scheduler_.on_all_sleep();
    if (watches)
        watch(worker);
    else
        worker.signal.sleep(); // whoever takes it out of the list also takes its place
}

void WorkerPool::watch(Worker& worker)
{
    OutsideEvents& events = scheduler_.events();
    for (;;) {
        WaitNode* const due = events.sleep();
        {
            const LockScope scope(lock_);
            if (due == nullptr && !watcher_is_called_) {
                events.wake(due);
                continue; // called because of an earlier deadline, or it was taken back
            }
            watcher_.store(nullptr);
            if (!watcher_is_called_) {
                take_place();
                worker.is_searching = true; // before the tasks are ready, so that they
                searching_.fetch_add(1);    // do not wake another one for nothing
            }
        }
        events.wake(due);
        return;
    }
}

void WorkerPool::call_watcher()
{
    watcher_is_called_ = true;
    scheduler_.events().call_watcher();
}

bool WorkerPool::lacks_watcher() const noexcept
{
    return watcher_.load() == nullptr && scheduler_.events().is_anything_awaited();
}

void WorkerPool::end_search(Worker& worker)
{
    assert(worker.is_searching);
    worker.is_searching = false;
    // Stop searching first, look second: tasks added meanwhile woke nobody.
    if (searching_.fetch_sub(1) == 1 && scheduler_.has_ready_tasks())
        work_was_added();
}

void WorkerPool::add_place()
{
    free_places_.fetch_add(1);
    if (scheduler_.has_ready_tasks() || lacks_watcher())
        work_was_added();
}

void WorkerPool::remove_place() { take_place(); }

std::size_t WorkerPool::count_threads()
{
    const LockScope scope(lock_);
    return static_cast<std::size_t>(std::ranges::count_if(
        workers_, [](const auto& worker) { return worker->has_own_thread; }));
}

std::int64_t WorkerPool::thread_that_runs(const Task& task)
{
    std::int64_t thread = 0;
    for_each_worker([&](const Worker& worker) {
        if (worker.running_task() == &task)
            thread = worker.system_thread();
    });
    return thread;
}

void WorkerPool::thread_leaves()
{
    add_place(); // first, so that all do not seem to sleep while a task of its lane is ready
    const LockScope scope(lock_);
    ++away_;
}

void WorkerPool::thread_returns()
{
    {
        const LockScope scope(lock_);
        --away_;
    }
    remove_place();
}

void WorkerPool::sleep_until_somebody_runs(sync::Signal& signal)
{
    sleeping_monitor_.store(&signal);
    const bool nobody_runs =
        free_places_.load() == static_cast<std::int64_t>(limits_.cores);
    if (!nobody_runs && sleeping_monitor_.exchange(nullptr) != nullptr)
        return;
    signal.sleep(); // also when somebody just took the pointer: its wake is on the way
    sleeping_monitor_.store(nullptr);
}

void WorkerPool::wake(Worker& worker)
{
    const LockScope scope(lock_);
    if (watcher_.load() == &worker && can_call_watcher()) {
        take_place();
        call_watcher();
    } else if (take_out_of_sleepers(worker)) {
        take_place();
        worker.signal.wake();
    } // else it is awake, and looks at its reasons before it sleeps
}

bool WorkerPool::take_out_of_sleepers(Worker& worker)
{
    const auto place = std::ranges::find(sleepers_, &worker);
    if (place == sleepers_.end())
        return false;
    sleepers_.erase(place);
    return true;
}

void WorkerPool::start_searching_worker()
{
    const auto stop_program = [](const std::string& reason) {
        slang_rt_panic("RT0003", reason.c_str());
    };
    if (limits_.most_threads > 0 && workers_.size() >= limits_.most_threads)
        stop_program("exceeded SLANG_MAX_THREADS (" +
                     std::to_string(limits_.most_threads) +
                     "): that many threads are in blocking calls");
    workers_.push_back(std::make_unique<Worker>(scheduler_, workers_.size()));
    Worker& worker = *workers_.back();
    worker.has_own_thread = true;
    worker.is_searching = true;
    // Under the lock, so that stop() finds every thread started.
    const bool started = worker.thread.start(
        [](void* self) { static_cast<Worker*>(self)->run_thread(); }, &worker,
        limits_.stack_bytes);
    if (!started)
        stop_program("the system cannot start another thread; " +
                     std::to_string(workers_.size() - 1) + " run already");
}

void WorkerPool::stop()
{
    std::vector<Worker*> to_join;
    {
        const LockScope scope(lock_);
        stopping_.store(true); // from here on nobody is started
        for (Worker* const sleeper : sleepers_)
            sleeper->signal.wake();
        sleepers_.clear();
        if (can_call_watcher())
            call_watcher();
        for (const auto& worker : workers_)
            if (worker->has_own_thread)
                to_join.push_back(worker.get());
    }
    for (Worker* const worker : to_join) {
        worker->thread.join();
        worker->has_own_thread = false;
    }
}

} // namespace slang::rt
