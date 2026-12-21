/// @file
/// @brief Bounded/unbounded thread-safe MPMC typed channel (`Chan![T]`) runtime.

#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_profile.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

/// @cond
struct SlangChan {
    std::atomic<int64_t> ref_count{1};
    size_t cap = 0; // 0 = unbounded
    bool closed = false;
    SlangWordDtor elem_dtor = nullptr; // destroys values never received
    std::deque<int64_t> queue;
    std::mutex mu;
    std::condition_variable not_empty;
    std::condition_variable not_full;
};

extern "C" {

SlangChan* slang_rt_chan_new(size_t cap)
{
    auto* ch = new SlangChan{};
    ch->cap = cap;
    return ch;
}

void slang_rt_chan_set_elem_dtor(SlangChan* ch, SlangWordDtor dtor)
{
    if (ch != nullptr)
        ch->elem_dtor = dtor;
}

void slang_rt_chan_send(SlangChan* ch, int64_t value)
{
    if (ch == nullptr)
        return;
    std::unique_lock lock(ch->mu);
    if (ch->cap > 0 && !ch->closed && ch->queue.size() >= ch->cap) {
        slang_rt_coro_enter_blocking();
        ch->not_full.wait(lock, [ch]() {
            return ch->closed || ch->queue.size() < ch->cap;
        });
        slang_rt_coro_exit_blocking();
    }
    if (ch->closed) {
        lock.unlock();
        slang_rt_panic("RT0007", "send on closed channel");
        return;
    }
    ch->queue.push_back(value);
    lock.unlock();
    ch->not_empty.notify_one();
}

int64_t slang_rt_chan_recv(SlangChan* ch, int32_t* ok)
{
    if (ch == nullptr) {
        if (ok != nullptr) *ok = 0;
        return 0;
    }
    std::unique_lock lock(ch->mu);
    if (!ch->closed && ch->queue.empty()) {
        slang_rt_coro_enter_blocking();
        ch->not_empty.wait(lock, [ch]() {
            return ch->closed || !ch->queue.empty();
        });
        slang_rt_coro_exit_blocking();
    }
    if (ch->queue.empty()) {
        if (ok != nullptr) *ok = 0;
        return 0;
    }
    const int64_t val = ch->queue.front();
    ch->queue.pop_front();
    if (ok != nullptr)
        *ok = 1;
    lock.unlock();
    ch->not_full.notify_one();
    return val;
}

int32_t slang_rt_chan_try_recv(SlangChan* ch, int64_t* out_val, int32_t* out_ok)
{
    if (ch == nullptr) {
        if (out_val != nullptr) *out_val = 0;
        if (out_ok != nullptr) *out_ok = 0;
        return 1;
    }
    std::unique_lock lock(ch->mu);
    if (!ch->queue.empty()) {
        const int64_t val = ch->queue.front();
        ch->queue.pop_front();
        if (out_val != nullptr) *out_val = val;
        if (out_ok != nullptr) *out_ok = 1;
        lock.unlock();
        ch->not_full.notify_one();
        return 1;
    }
    if (ch->closed) {
        if (out_val != nullptr) *out_val = 0;
        if (out_ok != nullptr) *out_ok = 0;
        return 1;
    }
    return 0;
}

int32_t slang_rt_chan_try_send(SlangChan* ch, int64_t value)
{
    if (ch == nullptr)
        return 0;
    std::unique_lock lock(ch->mu);
    if (ch->closed) {
        lock.unlock();
        slang_rt_panic("RT0007", "send on closed channel");
        return 0;
    }
    if (ch->cap > 0 && ch->queue.size() >= ch->cap)
        return 0;
    ch->queue.push_back(value);
    lock.unlock();
    ch->not_empty.notify_one();
    return 1;
}

void slang_rt_coro_yield(void)
{
    slang_rt_profile_record_coro_yield();
    std::this_thread::yield();
}

void slang_rt_chan_close(SlangChan* ch)
{
    if (ch == nullptr)
        return;
    {
        std::lock_guard lock(ch->mu);
        ch->closed = true;
    }
    ch->not_empty.notify_all();
    ch->not_full.notify_all();
}

void slang_rt_chan_retain(SlangChan* ch)
{
    if (ch != nullptr)
        ch->ref_count.fetch_add(1, std::memory_order_relaxed);
}

void slang_rt_chan_drop(SlangChan* ch)
{
    if (ch == nullptr ||
        ch->ref_count.fetch_sub(1, std::memory_order_acq_rel) != 1)
        return;
    if (ch->elem_dtor != nullptr) {
        for (const int64_t word : ch->queue)
            ch->elem_dtor(word);
    }
    delete ch;
}

} // extern "C"
/// @endcond
