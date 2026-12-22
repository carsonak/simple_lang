/// @file
/// @brief Listing, cancelling and awaiting detached tasks.

#include "detached_tasks.hpp"

#include <cassert>
#include <vector>

namespace slang::rt {

using sync::LockScope;

bool DetachedTasks::add(Task& task)
{
    const LockScope scope(lock_);
    task.previous_detached = nullptr;
    task.next_detached = first_;
    if (first_ != nullptr)
        first_->previous_detached = &task;
    first_ = &task;
    return !program_ends_;
}

void DetachedTasks::remove(Task& task)
{
    const LockScope scope(lock_);
    (task.previous_detached != nullptr ? task.previous_detached->next_detached : first_) =
        task.next_detached;
    if (task.next_detached != nullptr)
        task.next_detached->previous_detached = task.previous_detached;
    // Under the lock: the waiting thread takes it before its signal goes away.
    if (first_ == nullptr && waiting_ != nullptr)
        waiting_->wake();
}

std::vector<TaskReference> DetachedTasks::list()
{
    const LockScope scope(lock_);
    std::vector<TaskReference> tasks;
    for (Task* task = first_; task != nullptr; task = task->next_detached)
        tasks.emplace_back(*task);
    return tasks;
}

bool DetachedTasks::cancel_all_and_wait(std::int64_t longest_wait_ns)
{
    const std::int64_t deadline = sync::now_ns() + longest_wait_ns;
    sync::Signal all_ended;
    std::vector<Task*> to_cancel;
    {
        const LockScope scope(lock_);
        program_ends_ = true;
        if (first_ == nullptr)
            return true;
        waiting_ = &all_ended;
        for (Task* task = first_; task != nullptr; task = task->next_detached) {
            task->add_reference(); // it may end before we come to it
            to_cancel.push_back(task);
        }
    }
    for (Task* const task : to_cancel) {
        task->request_cancel();
        task->drop_reference();
    }
    // A task that ends may first detach another one, which wakes us too early.
    for (;;) {
        const bool in_time = all_ended.sleep_until(deadline);
        const LockScope scope(lock_);
        if (first_ != nullptr && in_time)
            continue;
        waiting_ = nullptr;
        return first_ == nullptr;
    }
}

} // namespace slang::rt
