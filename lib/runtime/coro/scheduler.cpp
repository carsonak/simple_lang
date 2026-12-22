/// @file
/// @brief Passing tasks between queues and workers; running `main`.

#include "scheduler.hpp"

#include "deadlock.hpp"
#include "process_threads.hpp"

#include <cassert>
#include <vector>

namespace slang::rt {

namespace {
sync::Atomic<Scheduler*> g_current_scheduler{nullptr};
} // namespace

Scheduler::Scheduler(const SchedulerSettings& settings)
    : settings_(settings),
      lanes_(std::make_unique<ReadyQueue[]>(settings.limits.cores)),
      events_(settings.limits.cores), pool_(*this, settings.limits), monitor_(*this)
{
    [[maybe_unused]] Scheduler* const before = g_current_scheduler.exchange(this);
    assert(before == nullptr);
}

Scheduler::~Scheduler()
{
    pool_.stop();
    monitor_.stop();
    g_current_scheduler.store(nullptr);
}

Scheduler* Scheduler::current() noexcept { return g_current_scheduler.load(); }

void submit(Task& task, Placement placement)
{
    Scheduler::current()->submit(task, placement);
}

bool remember_detached(Task& task)
{
    return Scheduler::current()->detached_tasks().add(task);
}

void forget_detached(Task& task)
{
    Scheduler::current()->detached_tasks().remove(task);
}

void start_timer(WaitNode& node)
{
    const Worker* const worker = Worker::current();
    Scheduler::current()->events().add(node, worker != nullptr ? worker->number : 0);
}

void stop_timer(WaitNode& node) { Scheduler::current()->events().remove(node); }

void Scheduler::submit(Task& task, Placement placement)
{
    if (settings_.has_monitor)
        monitor_.start_once();
    const Worker* const worker = Worker::current();
    ReadyQueue& queue = worker != nullptr ? lane_of(*worker) : shared_queue_;
    if (placement == Placement::Next)
        queue.add_next(task);
    else
        queue.add_last(task);
    pool_.work_was_added();
}

void Scheduler::run_main(Task& main_task)
{
    Worker& worker = pool_.adopt_this_thread();
    main_worker_ = &worker;
    main_task_ = &main_task;
    main_task.private_.is_main = true;
    // Straight into the lane: this thread takes it, and there is nothing to watch yet.
    lane_of(worker).add_last(main_task);
    worker.run(&main_has_ended_);
    pool_.main_has_left();
}

void Scheduler::on_main_ended()
{
    main_has_ended_.store(true);
    pool_.wake(*main_worker_);
}

Task* Scheduler::find_task(Worker& worker, std::uint64_t turn)
{
    if (turn % kTurnsUntilElsewhere == 0) {
        look_outside();
        const std::uint64_t queue =
            (turn / kTurnsUntilElsewhere) % (settings_.limits.cores + 1U);
        ReadyQueue& elsewhere =
            queue == settings_.limits.cores ? shared_queue_ : lanes_[queue];
        if (Task* const task = elsewhere.take())
            return task;
    }
    if (Task* const task = lane_of(worker).take())
        return task;
    if (Task* const task = shared_queue_.take())
        return task;
    return steal_for(worker);
}

void Scheduler::look_outside()
{
    if (!pool_.lacks_watcher())
        return;
    events_.wake(events_.claim_due());
    // The last worker may have gone to sleep in between, and left the question to us.
    if (Worker::current() == nullptr && pool_.do_all_sleep())
        on_all_sleep();
}

void Scheduler::on_all_sleep()
{
    if (main_has_ended_.load()) {
        if (sync::Signal* const waiting = waits_until_all_sleep_.exchange(nullptr))
            waiting->wake();
        return;
    }
    // Without a task for `main`, its thread is none of ours and may do anything.
    if (main_task_ == nullptr || pool_.is_stopping() || events_.can_wake_somebody() ||
        has_ready_tasks() || !pool_.do_all_sleep())
        return;
    // A C library may have threads that wake a coroutine some day.
    const std::size_t known = 1 + pool_.count_threads() + (monitor_.is_started() ? 1U : 0U);
    if (count_process_threads() > known)
        return;
    // The last worker and the monitor may both have come here.
    if (has_reported_deadlock_.exchange(true))
        return;
    std::vector<TaskReference> first_tasks = detached_tasks_.list();
    first_tasks.emplace(first_tasks.begin(), *main_task_);
    stop_because_all_wait(first_tasks);
}

void Scheduler::stop_if_tasks_are_left(std::int64_t longest_wait_ns)
{
    if (detached_tasks_.list().empty())
        return;
    main_has_ended_.store(true);
    sync::Signal all_sleep;
    waits_until_all_sleep_.store(&all_sleep);
    // Announced first, looked second; whoever goes to sleep last does the reverse.
    const bool was_woken =
        !pool_.do_all_sleep() &&
        all_sleep.sleep_until(sync::now_ns() + longest_wait_ns);
    if (waits_until_all_sleep_.exchange(nullptr) == nullptr && !was_woken)
        all_sleep.sleep(); // somebody took it, and its wake is on the way
    // Whoever still runs, or waits for something outside, may wake the others.
    if (!pool_.do_all_sleep() || events_.can_wake_somebody() || has_ready_tasks())
        return;
    if (const std::vector<TaskReference> left = detached_tasks_.list(); !left.empty())
        stop_because_left_behind(left);
}

Task* Scheduler::steal_for(Worker& worker)
{
    const std::uint32_t lanes = settings_.limits.cores;
    ReadyQueue& own = lane_of(worker);
    const std::uint64_t first = worker.random();
    for (std::uint32_t i = 0; i < lanes; ++i) {
        ReadyQueue& victim = lanes_[(first + i) % lanes];
        if (&victim == &own)
            continue;
        if (Task* const task = victim.steal_half_into(own)) {
            // On their way the tasks were in no queue, so others may have missed them.
            if (own.has_tasks())
                pool_.work_was_added();
            return task;
        }
    }
    return nullptr;
}

bool Scheduler::has_ready_tasks() const noexcept
{
    if (shared_queue_.has_tasks())
        return true;
    for (std::uint32_t i = 0; i < settings_.limits.cores; ++i)
        if (lanes_[i].has_tasks())
            return true;
    return false;
}

} // namespace slang::rt
