/// @file
/// @brief Passing tasks between queues and workers; running `main`.

#include "scheduler.hpp"

#include "deadlock.hpp"
#include "process_threads.hpp"
#include "race_view.hpp"

#include <cassert>
#include <utility>
#include <vector>

namespace slang::rt {

namespace {
sync::Atomic<Scheduler*> g_current_scheduler{nullptr};
} // namespace

Scheduler::Scheduler(const SchedulerSettings& settings)
    : settings_(settings), lanes_(std::make_unique<ReadyQueue[]>(settings.limits.cores)),
      events_(settings.limits.cores), pool_(*this, settings.limits), monitor_(*this) {
  [[maybe_unused]] Scheduler* const before = g_current_scheduler.exchange(this);
  assert(before == nullptr);
}

Scheduler::~Scheduler() {
  pool_.stop();
  monitor_.stop();
  g_current_scheduler.store(nullptr);
}

Scheduler* Scheduler::current() noexcept {
  return g_current_scheduler.load();
}

void submit(Task& task, Placement placement) {
  Scheduler::current()->submit(task, placement);
}

bool remember_detached(Task& task) {
  const Hidden from_race_detector;
  return Scheduler::current()->detached_tasks().add(task);
}

void forget_detached(Task& task) {
  DetachedTasks& tasks = Scheduler::current()->detached_tasks();
  comes_before(&tasks); // the end of the program waits for this
  const Hidden from_race_detector;
  tasks.remove(task);
}

void start_timer(WaitNode& node) {
  const Hidden from_race_detector;
  const Worker* const worker = Worker::current();
  Scheduler::current()->events().add(node, worker != nullptr ? worker->number : 0);
}

void stop_timer(WaitNode& node) {
  const Hidden from_race_detector;
  Scheduler::current()->events().remove(node);
}

void Scheduler::submit(Task& task, Placement placement) {
  comes_before(&task); // whoever starts or wakes it
  const Hidden from_race_detector;
  if (settings_.has_monitor)
    monitor_.start_once();
  Worker* const worker = Worker::current();
  // To find races, an order that nobody has promised must not be the usual one.
  if (kHasRaceDetector && worker != nullptr && worker->random() % 2 == 0)
    placement = Placement::Last;
  // Who gave up its turn goes behind the tasks of all, also those that the monitor or a plain
  // thread has woken. In the lane it would be found first again and again.
  const bool stays_here = worker != nullptr && placement == Placement::Next;
  ReadyQueue& queue = stays_here ? lane_of(*worker) : shared_queue_;
  if (placement == Placement::Next)
    queue.add_next(task);
  else
    queue.add_last(task);
  pool_.work_was_added();
}

void Scheduler::run_main(Task& main_task, OnMainEnded on_main_ended) {
  Worker& worker = pool_.adopt_this_thread();
  main_worker_ = &worker;
  main_task_ = &main_task;
  on_main_ended_ = std::move(on_main_ended);
  main_task.private_.is_main = true;
  comes_before(&main_task);
  // Straight into the lane: this thread takes it, and there is nothing to watch yet.
  lane_of(worker).add_last(main_task);
  worker.run(&may_main_return_);
  comes_after(&main_task);
  pool_.thread_leaves();
}

void Scheduler::on_main_ended(const Worker& worker) {
  main_has_ended_.store(true);
  const bool is_first_thread = &worker == main_worker_;
  if (on_main_ended_) {
    // It may take long, and is no task: another worker takes over meanwhile.
    if (!is_first_thread)
      pool_.thread_leaves();
    Task* const main_task = main_task_; // read before the order that it stands for is known
    {
      const Shown to_race_detector;
      comes_after(main_task);
      on_main_ended_(is_first_thread);
      comes_before(main_task); // run_main() goes on from here
    }
    if (!is_first_thread)
      pool_.thread_returns();
  }
  may_main_return_.store(true);
  pool_.wake(*main_worker_);
}

Task* Scheduler::find_task(Worker& worker, std::uint64_t turn) {
  if (turn % kTurnsUntilElsewhere == 0) {
    look_outside();
    const std::uint64_t queue = (turn / kTurnsUntilElsewhere) % (settings_.limits.cores + 1U);
    ReadyQueue& elsewhere = queue == settings_.limits.cores ? shared_queue_ : lanes_[queue];
    if (Task* const task = elsewhere.take())
      return task;
  }
  if (Task* const task = lane_of(worker).take())
    return task;
  if (Task* const task = shared_queue_.take())
    return task;
  return steal_for(worker);
}

void Scheduler::look_outside() {
  if (!pool_.lacks_watcher())
    return;
  events_.wake(events_.claim_due());
  // The last worker may have gone to sleep in between, and left the question to us.
  if (Worker::current() == nullptr && pool_.do_all_sleep())
    on_all_sleep();
}

bool Scheduler::does_everybody_wait() {
  return !events_.can_wake_somebody() && !has_ready_tasks() && pool_.do_all_sleep();
}

void Scheduler::on_all_sleep() {
  if (main_has_ended_.load()) {
    if (sync::Signal* const waiting = waits_until_all_sleep_.exchange(nullptr))
      waiting->wake();
    return;
  }
  // Without a task for `main`, its thread is none of ours and may do anything.
  if (main_task_ == nullptr || pool_.is_stopping() || !does_everybody_wait())
    return;
  // A C library may have threads that wake a coroutine some day.
  const std::size_t known = 1 + pool_.count_threads() + (monitor_.is_started() ? 1U : 0U);
  if (count_process_threads() > known)
    return;
  // Or one had such a thread, which has woken somebody since the first look and has ended.
  if (!does_everybody_wait())
    return;
  // The last worker and the monitor may both have come here.
  if (has_reported_deadlock_.exchange(true))
    return;
  std::vector<TaskReference> first_tasks = detached_tasks_.list();
  first_tasks.emplace(first_tasks.begin(), *main_task_);
  stop_because_all_wait(first_tasks);
}

bool Scheduler::stop_if_tasks_are_left(std::int64_t deadline_ns) {
  if (detached_tasks_.list().empty())
    return true;
  main_has_ended_.store(true);
  sync::Signal all_sleep;
  waits_until_all_sleep_.store(&all_sleep);

  // Announced first, looked second; whoever goes to sleep last does the reverse.
  const bool was_woken = !pool_.do_all_sleep() && all_sleep.sleep_until(deadline_ns);
  if (waits_until_all_sleep_.exchange(nullptr) == nullptr && !was_woken)
    all_sleep.sleep(); // somebody took it, and its wake is on the way
  // Whoever still runs, or waits for something outside, may wake the others.
  const bool do_all_wait = pool_.do_all_sleep();
  if (!do_all_wait || events_.can_wake_somebody() || has_ready_tasks())
    return do_all_wait || detached_tasks_.list().empty();
  if (const std::vector<TaskReference> left = detached_tasks_.list(); !left.empty())
    stop_because_left_behind(left);
  return true;
}

Task* Scheduler::steal_for(Worker& worker) {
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

bool Scheduler::has_ready_tasks() const noexcept {
  if (shared_queue_.has_tasks())
    return true;
  for (std::uint32_t i = 0; i < settings_.limits.cores; ++i)
    if (lanes_[i].has_tasks())
      return true;
  return false;
}

} // namespace slang::rt
