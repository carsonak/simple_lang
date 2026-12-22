/// @file
/// @brief Passing tasks between queues and workers; running `main`.

#include "scheduler.hpp"

#include <cassert>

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

void start_timer(TimerNode& node)
{
    const Worker* const worker = Worker::current();
    Scheduler::current()->events().add(node, worker != nullptr ? worker->number : 0);
}

void stop_timer(TimerNode& node) { Scheduler::current()->events().remove(node); }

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
    // Straight into the lane: this thread takes it, and there is nothing to watch yet.
    lane_of(worker).add_last(main_task);
    worker.run(&main_has_ended_);
    pool_.add_place(); // this thread runs no more tasks, so another may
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
    if (pool_.lacks_watcher())
        wake_all(events_.claim_due());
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
