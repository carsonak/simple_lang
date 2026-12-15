/// @file
/// @brief Coroutine-aware Mutex, Semaphore, and WaitGroup runtime primitives for `std.sync`.

#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_sync.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

/// @cond
struct SlangMutex {
    std::atomic<bool> locked{false};
};

struct SlangSemaphore {
    std::mutex mu;
    std::condition_variable cv;
    int64_t permits = 0;
};

struct SlangWaitGroup {
    std::mutex mu;
    std::condition_variable cv;
    int64_t count = 0;
};

extern "C" {

SlangMutex* slang_rt_mutex_new(void) { return new SlangMutex{}; }

void slang_rt_mutex_lock(SlangMutex* m)
{
    if (m == nullptr)
        return;
    while (m->locked.exchange(true, std::memory_order_acquire))
        slang_rt_coro_yield();
}

int32_t slang_rt_mutex_try_lock(SlangMutex* m)
{
    if (m == nullptr)
        return 0;
    return m->locked.exchange(true, std::memory_order_acquire) ? 0 : 1;
}

void slang_rt_mutex_unlock(SlangMutex* m)
{
    if (m != nullptr)
        m->locked.store(false, std::memory_order_release);
}

void slang_rt_mutex_drop(SlangMutex* m) { delete m; }

SlangSemaphore* slang_rt_sem_new(int64_t permits)
{
    auto* s = new SlangSemaphore{};
    s->permits = permits > 0 ? permits : 0;
    return s;
}

void slang_rt_sem_acquire(SlangSemaphore* s)
{
    if (s == nullptr)
        return;
    std::unique_lock lock(s->mu);
    s->cv.wait(lock, [s]() { return s->permits > 0; });
    --s->permits;
}

int32_t slang_rt_sem_try_acquire(SlangSemaphore* s)
{
    if (s == nullptr)
        return 0;
    std::lock_guard lock(s->mu);
    if (s->permits <= 0)
        return 0;
    --s->permits;
    return 1;
}

void slang_rt_sem_release(SlangSemaphore* s)
{
    if (s == nullptr)
        return;
    {
        std::lock_guard lock(s->mu);
        ++s->permits;
    }
    s->cv.notify_one();
}

void slang_rt_sem_drop(SlangSemaphore* s) { delete s; }

SlangWaitGroup* slang_rt_wg_new(void) { return new SlangWaitGroup{}; }

void slang_rt_wg_add(SlangWaitGroup* wg, int64_t delta)
{
    if (wg == nullptr)
        return;
    std::lock_guard lock(wg->mu);
    wg->count += delta;
    if (wg->count <= 0) {
        wg->count = 0;
        wg->cv.notify_all();
    }
}

void slang_rt_wg_done(SlangWaitGroup* wg) { slang_rt_wg_add(wg, -1); }

void slang_rt_wg_wait(SlangWaitGroup* wg)
{
    if (wg == nullptr)
        return;
    std::unique_lock lock(wg->mu);
    wg->cv.wait(lock, [wg]() { return wg->count <= 0; });
}

void slang_rt_wg_drop(SlangWaitGroup* wg) { delete wg; }

} // extern "C"
/// @endcond
