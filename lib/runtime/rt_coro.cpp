/// @file
/// @brief M:N work-stealing coroutine/task scheduler, `sysmon` monitor, and `Task![T]` runtime.

#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_profile.h"
#include "slang/runtime/rt_stack.h"

#include "rt_trace.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

/// @cond
struct SlangTask {
    SlangTaskEntry entry = nullptr;
    void* env = nullptr;
    std::atomic<bool> done{false};
    std::atomic<bool> cancelled{false};
    std::atomic<bool> waited{false};
    std::atomic<bool> detached{false};
    std::atomic<int> ref_count{2}; // 1 for scheduler execution, 1 for owning handle
    int64_t result = 0;
    void (*env_dtor)(void*) = nullptr;   // destroys env if entry never runs
    SlangWordDtor result_dtor = nullptr; // destroys a result nobody claimed
    std::uintptr_t spawned_at = 0;       // return address of the spawning call, for traces
    bool result_taken = false;           // guarded by mu
    std::mutex mu;
    std::condition_variable cv;
};
/// @endcond

namespace {

/// @brief Releases one reference to @p task, deleting when both handle and worker finish.
/// @param task Target task control block.
void release_task(SlangTask* task) noexcept
{
    if (task != nullptr &&
        task->ref_count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        if (task->result_dtor != nullptr && !task->result_taken &&
            task->result != 0) {
            task->result_dtor(task->result);
        }
        delete task;
    }
}

/// @brief M:N work-stealing worker pool paired with a lightweight `sysmon` monitor thread.
class CoroScheduler {
public:
    CoroScheduler()
    {
        const unsigned hw = std::thread::hardware_concurrency();
        const unsigned n_workers = hw >= 2 ? std::min(hw, 4U) : 2U;
        queues_.resize(n_workers);
        queue_mus_ = std::make_unique<std::mutex[]>(n_workers);
        worker_busy_ = std::make_unique<std::atomic<bool>[]>(n_workers);
        for (unsigned i = 0; i < n_workers; ++i)
            worker_busy_[i].store(false, std::memory_order_relaxed);

        workers_.reserve(n_workers);
        for (unsigned i = 0; i < n_workers; ++i) {
            workers_.emplace_back([this, i]() { worker_loop(i); });
        }
        sysmon_ = std::thread([this]() { sysmon_loop(); });
    }

    ~CoroScheduler()
    {
        {
            std::lock_guard lock(wake_mu_);
            stopping_.store(true, std::memory_order_release);
        }
        wake_cv_.notify_all();
        sysmon_cv_.notify_all();
        if (sysmon_.joinable())
            sysmon_.join();
        for (auto& w : workers_) {
            if (w.joinable())
                w.join();
        }
    }

    void submit(SlangTask* task)
    {
        unfinished_.fetch_add(1, std::memory_order_relaxed);
        const std::size_t idx =
            next_shard_.fetch_add(1, std::memory_order_relaxed) % queues_.size();
        {
            std::lock_guard lock(queue_mus_[idx]);
            queues_[idx].push_back(task);
        }
        pending_count_.fetch_add(1, std::memory_order_release);
        wake_cv_.notify_one();
    }

    /// @brief Blocks until every submitted task ran and was released.
    void wait_idle()
    {
        std::unique_lock lock(idle_mu_);
        idle_cv_.wait(lock, [this]() {
            return unfinished_.load(std::memory_order_acquire) == 0;
        });
    }

private:
    SlangTask* pop_or_steal(unsigned self_id)
    {
        // Pop LIFO from own deque first for cache locality.
        {
            std::lock_guard lock(queue_mus_[self_id]);
            if (!queues_[self_id].empty()) {
                SlangTask* t = queues_[self_id].back();
                queues_[self_id].pop_back();
                return t;
            }
        }
        // Work-steal FIFO from peer workers.
        const std::size_t n = queues_.size();
        for (std::size_t offset = 1; offset < n; ++offset) {
            const std::size_t victim = (self_id + offset) % n;
            std::lock_guard lock(queue_mus_[victim]);
            if (!queues_[victim].empty()) {
                SlangTask* t = queues_[victim].front();
                queues_[victim].pop_front();
                return t;
            }
        }
        return nullptr;
    }

    void worker_loop(unsigned id)
    {
        slang_rt_stack_watch();
        while (true) {
            SlangTask* task = pop_or_steal(id);
            if (task == nullptr) {
                std::unique_lock lock(wake_mu_);
                if (stopping_.load(std::memory_order_acquire) &&
                    pending_count_.load(std::memory_order_acquire) == 0) {
                    return;
                }
                wake_cv_.wait_for(lock, std::chrono::milliseconds(5));
                continue;
            }

            pending_count_.fetch_sub(1, std::memory_order_acq_rel);
            worker_busy_[id].store(true, std::memory_order_release);
            if (!task->cancelled.load(std::memory_order_acquire) &&
                task->entry != nullptr) {
                slang::rt::set_coroutine_start(task->spawned_at);
                task->result = task->entry(task->env);
                slang::rt::set_coroutine_start(0);
            } else if (task->env_dtor != nullptr && task->env != nullptr) {
                task->env_dtor(task->env);
            }
            {
                std::lock_guard lock(task->mu);
                task->done.store(true, std::memory_order_release);
            }
            task->cv.notify_all();
            worker_busy_[id].store(false, std::memory_order_release);
            release_task(task);
            if (unfinished_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                // The lock keeps a waiter from missing this between its check
                // and its sleep.
                std::lock_guard lock(idle_mu_);
                idle_cv_.notify_all();
            }
        }
    }

    void sysmon_loop()
    {
        std::unique_lock lock(wake_mu_);
        while (!stopping_.load(std::memory_order_acquire)) {
            sysmon_cv_.wait_for(lock, std::chrono::milliseconds(10));
            if (pending_count_.load(std::memory_order_acquire) > 0)
                wake_cv_.notify_all();
        }
    }

    std::vector<std::deque<SlangTask*>> queues_;
    std::unique_ptr<std::mutex[]> queue_mus_;
    std::unique_ptr<std::atomic<bool>[]> worker_busy_;
    std::vector<std::thread> workers_;
    std::thread sysmon_;
    std::mutex wake_mu_;
    std::condition_variable wake_cv_;
    std::condition_variable sysmon_cv_;
    std::atomic<bool> stopping_{false};
    std::atomic<std::size_t> pending_count_{0};
    std::atomic<std::size_t> next_shard_{0};
    std::atomic<std::size_t> unfinished_{0}; // Queued or running.
    std::mutex idle_mu_;
    std::condition_variable idle_cv_;
};

/// @brief Returns the lazily initialized process-wide M:N coroutine scheduler.
/// @return Reference to CoroScheduler singleton.
CoroScheduler& scheduler()
{
    static CoroScheduler sched;
    return sched;
}

/// @brief Set once the first task is spawned, so waiting starts no threads.
std::atomic<bool> has_spawned{false};

} // namespace

/// @cond
extern "C" {

SlangTask* slang_rt_task_spawn(SlangTaskEntry entry, void* env)
{
    auto* task = new SlangTask{};
    task->entry = entry;
    task->env = env;
    // One byte back lies inside the call that started it.
    task->spawned_at = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - 1;
    slang_rt_profile_record_coro_spawn();
    has_spawned.store(true, std::memory_order_release);
    scheduler().submit(task);
    return task;
}

int64_t slang_rt_task_wait(SlangTask* task)
{
    if (task == nullptr)
        return 0;
    task->waited.store(true, std::memory_order_release);
    int64_t res = 0;
    {
        std::unique_lock lock(task->mu);
        task->cv.wait(lock, [task]() {
            return task->done.load(std::memory_order_acquire);
        });
        res = task->result;
    }
    release_task(task);
    return res;
}

void slang_rt_task_set_env_dtor(SlangTask* task, void (*dtor)(void* env))
{
    // The worker reads this only after observing `cancelled`, which the same
    // owner can only set later, so the release/acquire pair orders the write.
    if (task != nullptr)
        task->env_dtor = dtor;
}

void slang_rt_task_set_result_dtor(SlangTask* task, SlangWordDtor dtor)
{
    // Safe while the worker runs: it never reads this field, and the caller's
    // handle keeps the final release (which does) from happening first.
    if (task != nullptr)
        task->result_dtor = dtor;
}

int64_t slang_rt_task_take(SlangTask* task)
{
    if (task == nullptr)
        return 0;
    task->waited.store(true, std::memory_order_release);
    int64_t word = 0;
    {
        std::unique_lock lock(task->mu);
        task->cv.wait(lock, [task]() {
            return task->done.load(std::memory_order_acquire);
        });
        task->result_taken = true;
        word = task->result;
    }
    release_task(task);
    return word;
}

int32_t slang_rt_task_is_done(const SlangTask* task)
{
    if (task == nullptr)
        return 1;
    return task->done.load(std::memory_order_acquire) ? 1 : 0;
}

void slang_rt_task_cancel(SlangTask* task)
{
    if (task == nullptr)
        return;
    task->cancelled.store(true, std::memory_order_release);
    {
        std::unique_lock lock(task->mu);
        task->cv.wait(lock, [task]() {
            return task->done.load(std::memory_order_acquire);
        });
    }
    release_task(task);
}

void slang_rt_task_detach(SlangTask* task)
{
    if (task == nullptr)
        return;
    task->detached.store(true, std::memory_order_release);
    release_task(task);
}

void slang_rt_task_drop(SlangTask* task)
{
    if (task == nullptr)
        return;
    // Cancel-on-drop semantics: un-waited, un-detached tasks cancel and await cleanup.
    if (!task->waited.load(std::memory_order_acquire) &&
        !task->detached.load(std::memory_order_acquire)) {
        task->cancelled.store(true, std::memory_order_release);
        std::unique_lock lock(task->mu);
        task->cv.wait(lock, [task]() {
            return task->done.load(std::memory_order_acquire);
        });
    }
    release_task(task);
}

void slang_rt_tasks_finish(void)
{
    if (has_spawned.load(std::memory_order_acquire))
        scheduler().wait_idle();
}

} // extern "C"
/// @endcond
