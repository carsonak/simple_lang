/// @file
/// @brief Listing, cancelling and awaiting detached tasks.

#include "detached_tasks.hpp"

#include "race_view.hpp"

#include <cassert>
#include <vector>

namespace slang::rt {

using sync::LockScope;

bool DetachedTasks::add(Task& task) {
  const LockScope scope(lock_);
  task.previous_detached = nullptr;
  task.next_detached = first_;
  if (first_ != nullptr)
    first_->previous_detached = &task;
  first_ = &task;
  return !program_ends_;
}

void DetachedTasks::remove(Task& task) {
  const LockScope scope(lock_);
  (task.previous_detached != nullptr ? task.previous_detached->next_detached : first_) =
      task.next_detached;
  if (task.next_detached != nullptr)
    task.next_detached->previous_detached = task.previous_detached;
  // Under the lock: the waiting thread takes it before its signal goes away.
  if (first_ == nullptr && waiting_ != nullptr)
    waiting_->wake();
}

std::vector<TaskReference> DetachedTasks::list() {
  // Those who end take themselves out of the list hidden, so a look at it seems to be raced for.
  const Hidden from_race_detector;
  const LockScope scope(lock_);
  std::vector<TaskReference> tasks;
  for (Task* task = first_; task != nullptr; task = task->next_detached)
    tasks.emplace_back(*task);
  return tasks;
}

void DetachedTasks::cancel_all() {
  {
    const LockScope scope(lock_);
    program_ends_ = true;
  }
  // Not under the lock: a task that ends takes it. The references keep them alive.
  for (const TaskReference& task : list()) {
    // Unlike a look, a cancel comes before the end of the task, and this makes it visible to
    // ThreadSanitizer: who frees the task comes after whoever has given a reference back.
    task->add_reference();
    task->request_cancel();
    task->drop_reference();
  }
}

bool DetachedTasks::wait_until_none(std::int64_t deadline_ns) {
  sync::Signal all_ended;
  {
    const LockScope scope(lock_);
    if (first_ == nullptr)
      return true;
    waiting_ = &all_ended;
  }
  // A task that ends may first detach another one, which wakes us too early.
  for (;;) {
    const bool in_time = all_ended.sleep_until(deadline_ns);
    const LockScope scope(lock_);
    if (first_ != nullptr && in_time)
      continue;
    waiting_ = nullptr;
    return first_ == nullptr;
  }
}

} // namespace slang::rt
