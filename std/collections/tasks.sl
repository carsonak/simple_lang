/// @file std/collections/tasks.sl
/// @brief Waiting for several tasks: what `Task.all(tasks)` and `Task.race(tasks)` call.
///
/// Both own the tasks, so nothing is left over: whenever one of them ends early, also
/// because it was cancelled itself, the tasks that still run are cancelled and waited for.

import std.core;

extern "C" fun slang_rt_task_request_cancel(task: RawPtr);

/// `Task.all(tasks)`: waits for every task and returns the results in the order of `tasks`.
pub fun all_tasks![T](tasks: Vec![Task![T]]) -> Vec![T] {
    var results = Vec![T](cap: tasks.len());
    for task <- move tasks { results.push(wait task); }
    return results;
}

/// `Task.race(tasks)`: the result of the task that ends first. The others are cancelled,
/// and have ended when this returns. There has to be at least one task.
pub fun first_of_tasks![T](tasks: Vec![Task![T]]) -> T {
    assert(not tasks.is_empty(), msg: "Task.race needs at least one task");
    // Room for all, so that nobody who ends while the first result is read has to wait.
    const results = Chan![T](cap: tasks.len());
    var runners = Vec![Task![()]](cap: tasks.len());
    for task <- move tasks { runners.push(cor pass_on(move task, results.dup())); }
    const first = <-results;
    // They stop side by side; `runners` then waits for one after the other.
    for runner <- runners { request_cancel(runner.&); }
    return first;
}

/// Asks a task to stop, and does not wait for it.
@[unsafe]
fun request_cancel(task: *Task![()]) {
    slang_rt_task_request_cancel(ptr_read![RawPtr](task as RawPtr));
}

/// Sends the result of `task`. Cancelling this cancels `task`.
fun pass_on![T](task: Task![T], results: Chan![T]) { results <- wait task; }
