/// @file
/// @brief Stackless coroutine runtime, G-M-P M:N work-stealing scheduler,
///        per-worker frame free lists, monitor thread, and `Task![T]` runtime.

#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_profile.h"
#include "slang/runtime/rt_stack.h"

#include "rt_trace.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

/// @cond
#if defined(__SANITIZE_ADDRESS__)
#define SLANG_ASAN_ACTIVE 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SLANG_ASAN_ACTIVE 1
#else
#define SLANG_ASAN_ACTIVE 0
#endif
#else
#define SLANG_ASAN_ACTIVE 0
#endif
/// @endcond

/// @cond
namespace {

constexpr uint32_t kStateDone = 1U << 0U;
constexpr uint32_t kStateCancelled = 1U << 1U;
constexpr uint32_t kStateDetached = 1U << 2U;
constexpr uint32_t kStateResultTaken = 1U << 3U;
constexpr uint32_t kStateHasResult = 1U << 4U;
constexpr uint32_t kStateLegacy = 1U << 5U;

constexpr uint16_t kSuspendNone = 0;
constexpr uint16_t kSuspendYield = 1;
constexpr uint16_t kSuspendCallChild = 2;
constexpr uint16_t kSuspendWaitTask = 3;
constexpr uint16_t kSuspendCancelTask = 4;

constexpr uintptr_t kWaiterNone = 0;
constexpr uintptr_t kWaiterDone = 1;
constexpr uintptr_t kWaiterOsThread = 2;

constexpr std::size_t kLocalQueueCap = 256;
constexpr uint32_t kMaxRunNextStreak = 3;
constexpr uint64_t kGlobalPollStride = 61;

constexpr int64_t kPreemptNs = 10'000'000LL;  // 10 ms
constexpr int64_t kHandoffNs = 20'000'000LL;  // 20 ms
[[maybe_unused]] constexpr int64_t kSlowWarnNs = 1'000'000'000LL; // 1 s (checked builds)

constexpr std::array<std::size_t, 7> kSizeClasses{
    64, 128, 256, 512, 1024, 2048, 4096};
[[maybe_unused]] constexpr std::size_t kMaxCachedPerClass = 64;

int64_t steady_now_ns() noexcept
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

uint64_t xorshift64(uint64_t& s) noexcept
{
    uint64_t x = s;
    x ^= x << 13U;
    x ^= x >> 7U;
    x ^= x << 17U;
    s = x;
    return x;
}

/// @brief Per-OS-thread coroutine frame free list organized by power-of-two size classes.
struct ThreadFramePool {
    struct Node {
        Node* next;
    };
    std::array<Node*, kSizeClasses.size()> heads{};
    std::array<std::size_t, kSizeClasses.size()> counts{};

    ~ThreadFramePool()
    {
        for (std::size_t i = 0; i < heads.size(); ++i) {
            Node* cur = heads[i];
            while (cur != nullptr) {
                Node* next = cur->next;
                std::free(cur);
                cur = next;
            }
            heads[i] = nullptr;
            counts[i] = 0;
        }
    }

    static int class_for(std::size_t size) noexcept
    {
        for (std::size_t i = 0; i < kSizeClasses.size(); ++i) {
            if (size <= kSizeClasses[i])
                return static_cast<int>(i);
        }
        return -1;
    }

    void* alloc(std::size_t size) noexcept
    {
#if SLANG_ASAN_ACTIVE
        void* p = std::malloc(size == 0 ? 16 : size);
        if (p == nullptr)
            slang_rt_panic("RT0003", "out of memory allocating coroutine frame");
        return p;
#else
        const int cls = class_for(size);
        if (cls >= 0) {
            const auto idx = static_cast<std::size_t>(cls);
            if (heads[idx] != nullptr) {
                Node* n = heads[idx];
                heads[idx] = n->next;
                --counts[idx];
                return n;
            }
            void* p = std::malloc(kSizeClasses[idx]);
            if (p == nullptr)
                slang_rt_panic("RT0003", "out of memory allocating coroutine frame");
            return p;
        }
        void* p = std::malloc(size);
        if (p == nullptr)
            slang_rt_panic("RT0003", "out of memory allocating coroutine frame");
        return p;
#endif
    }

    void dealloc(void* ptr, std::size_t size) noexcept
    {
        if (ptr == nullptr)
            return;
#if SLANG_ASAN_ACTIVE
        (void)size;
        std::free(ptr);
#else
        const int cls = class_for(size);
        if (cls >= 0) {
            const auto idx = static_cast<std::size_t>(cls);
            if (counts[idx] < kMaxCachedPerClass) {
                auto* n = static_cast<Node*>(ptr);
                n->next = heads[idx];
                heads[idx] = n;
                ++counts[idx];
                return;
            }
        }
        std::free(ptr);
#endif
    }
};

thread_local ThreadFramePool tl_frame_pool;
std::atomic<uint8_t> g_dummy_preempt_flag{0};

unsigned detect_usable_cores() noexcept
{
    if (const char* env = std::getenv("SLANG_WORKERS");
        env != nullptr && env[0] != '\0') {
        const long v = std::strtol(env, nullptr, 10);
        if (v >= 1)
            return static_cast<unsigned>(v);
    }
    unsigned cores = std::thread::hardware_concurrency();
    if (cores == 0)
        cores = 1;
#if defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    if (::sched_getaffinity(0, sizeof(set), &set) == 0) {
        const int count = CPU_COUNT(&set);
        if (count > 0)
            cores = static_cast<unsigned>(count);
    }
    // Check cgroup v2 cpu.max ("<quota> <period>")
    if (std::ifstream f("/sys/fs/cgroup/cpu.max"); f) {
        std::string quota_str;
        long long period = 0;
        if (f >> quota_str >> period && quota_str != "max" && period > 0) {
            const long long quota = std::strtoll(quota_str.c_str(), nullptr, 10);
            if (quota > 0) {
                const unsigned cg =
                    static_cast<unsigned>((quota + period - 1) / period);
                if (cg > 0 && cg < cores)
                    cores = cg;
            }
        }
    } else if (std::ifstream fq("/sys/fs/cgroup/cpu/cpu.cfs_quota_us"),
               fp("/sys/fs/cgroup/cpu/cpu.cfs_period_us");
               fq && fp) {
        long long quota = -1;
        long long period = 0;
        if ((fq >> quota) && (fp >> period) && quota > 0 && period > 0) {
            const unsigned cg =
                static_cast<unsigned>((quota + period - 1) / period);
            if (cg > 0 && cg < cores)
                cores = cg;
        }
    }
#endif
    return cores == 0 ? 1U : cores;
}

std::size_t detect_max_threads() noexcept
{
    if (const char* env = std::getenv("SLANG_MAX_THREADS");
        env != nullptr && env[0] != '\0') {
        const long long v = std::strtoll(env, nullptr, 10);
        return v <= 0 ? 0U : static_cast<std::size_t>(v);
    }
    return sizeof(void*) == 4 ? 1000U : 10000U;
}

std::size_t detect_worker_stack_bytes() noexcept
{
    if (const char* env = std::getenv("SLANG_WORKER_STACK_KB");
        env != nullptr && env[0] != '\0') {
        const long long kb = std::strtoll(env, nullptr, 10);
        return kb > 0 ? static_cast<std::size_t>(kb) * 1024U : 0U;
    }
    return sizeof(void*) == 4 ? 1024U * 1024U : 0U;
}

bool detect_no_monitor() noexcept
{
    const char* env = std::getenv("SLANG_NO_MONITOR");
    return env != nullptr && env[0] != '\0' && env[0] != '0';
}

bool detect_sched_seed(uint64_t& out_seed) noexcept
{
    const char* env = std::getenv("SLANG_SCHED_SEED");
    if (env == nullptr || env[0] == '\0')
        return false;
    out_seed = std::strtoull(env, nullptr, 10);
    if (out_seed == 0)
        out_seed = 0x9e3779b97f4a7c15ULL;
    return true;
}

} // namespace

/// @brief Embedded coroutine frame header and `Task![T]` control block (96 bytes).
///
/// Must match the LLVM struct layout emitted by `Coroutines::promise_ty()`.
struct SlangTask {
    void* hdl = nullptr;                          // 0
    SlangTask* parent = nullptr;                  // 8
    std::atomic<SlangTask*> action_ptr{nullptr};  // 16
    std::atomic<uintptr_t> waiter{kWaiterNone};   // 24
    int64_t result_word = 0;                      // 32
    SlangWordDtor result_dtor = nullptr;          // 40
    std::uintptr_t spawned_at = 0;                // 48
    std::atomic<uint32_t>* cancel_root = nullptr; // 56
    const char* fn_name = nullptr;                // 64
    void* trace_stack = nullptr;                  // 72
    std::atomic<uint32_t> state{0};               // 80
    std::atomic<uint32_t> ref_count{1};           // 84
    uint32_t frame_size = 0;                      // 88
    uint16_t suspend_op = kSuspendNone;           // 92
    uint16_t drop_depth = 0;                      // 94
};
static_assert(sizeof(SlangTask) == 96, "SlangTask layout must be 96 bytes");

namespace {

/// @brief Legacy OS-thunk wrapper for `slang_rt_task_spawn`.
struct LegacyTask : SlangTask {
    SlangTaskEntry entry = nullptr;
    void* env = nullptr;
    void (*env_dtor)(void*) = nullptr;
};

void destroy_task_frame(SlangTask* task) noexcept
{
    if (task == nullptr)
        return;
    const uint32_t st = task->state.load(std::memory_order_acquire);
    if (task->result_dtor != nullptr && (st & kStateResultTaken) == 0 &&
        (st & kStateHasResult) != 0 && task->result_word != 0) {
        task->result_dtor(task->result_word);
    }
    if (task->trace_stack != nullptr) {
        slang::rt::destroy_trace_stack(task->trace_stack);
        task->trace_stack = nullptr;
    }
    if ((st & kStateLegacy) != 0) {
        delete static_cast<LegacyTask*>(task);
        return;
    }
    if (task->hdl != nullptr) {
        std::coroutine_handle<>::from_address(task->hdl).destroy();
    }
}

void release_task(SlangTask* task) noexcept
{
    if (task != nullptr &&
        task->ref_count.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        destroy_task_frame(task);
    }
}

void propagate_cancel(SlangTask* task) noexcept
{
    int depth = 0;
    while (task != nullptr && depth < 64) {
        task->state.fetch_or(kStateCancelled, std::memory_order_release);
        SlangTask* awaited = task->action_ptr.load(std::memory_order_acquire);
        if (awaited == nullptr || awaited == task)
            break;
        task = awaited;
        ++depth;
    }
}

/// @brief One logical processor (`P`) owning a 256-slot local run queue and preemption flag.
struct Processor {
    unsigned id = 0;
    std::mutex mu;
    std::array<SlangTask*, kLocalQueueCap> ring{};
    std::size_t head = 0;
    std::size_t tail = 0;
    std::size_t count = 0;

    SlangTask* run_next = nullptr;
    uint32_t run_next_streak = 0;
    uint64_t poll_ticks = 0;
    uint64_t rng = 1;
    uint32_t no_monitor_checks = 0;

    std::atomic<uint8_t> preempt_flag{0};
    std::atomic<uint64_t> turn_id{0};
    std::atomic<int64_t> turn_start_ns{0};
    std::atomic<const char*> active_fn{nullptr};
    std::atomic<bool> owned{false};
    std::atomic<bool> handed_off{false};
    std::atomic<bool> warned_slow{false};

    bool push_local_locked(SlangTask* t) noexcept
    {
        if (count >= kLocalQueueCap)
            return false;
        ring[tail] = t;
        tail = (tail + 1U) % kLocalQueueCap;
        ++count;
        return true;
    }

    SlangTask* pop_local_locked(bool seeded) noexcept
    {
        if (count == 0)
            return nullptr;
        if (seeded && count > 1) {
            const std::size_t pick = static_cast<std::size_t>(xorshift64(rng) % count);
            const std::size_t idx = (head + pick) % kLocalQueueCap;
            SlangTask* t = ring[idx];
            tail = (tail + kLocalQueueCap - 1U) % kLocalQueueCap;
            ring[idx] = ring[tail];
            --count;
            return t;
        }
        // LIFO for cache locality
        tail = (tail + kLocalQueueCap - 1U) % kLocalQueueCap;
        SlangTask* t = ring[tail];
        --count;
        return t;
    }

    std::size_t steal_half_into(std::vector<SlangTask*>& dst)
    {
        std::lock_guard lock(mu);
        if (count == 0)
            return 0;
        const std::size_t n = std::max<std::size_t>(1, count / 2);
        dst.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            dst.push_back(ring[head]);
            head = (head + 1U) % kLocalQueueCap;
            --count;
        }
        return n;
    }
};

thread_local Processor* tl_proc = nullptr;
thread_local bool tl_is_worker_thread = false;
thread_local SlangTask* tl_running_task = nullptr;

class CoroScheduler {
public:
    CoroScheduler()
        : num_procs_(detect_usable_cores()),
          max_threads_(detect_max_threads()),
          worker_stack_bytes_(detect_worker_stack_bytes()),
          no_monitor_(detect_no_monitor())
    {
        seeded_ = detect_sched_seed(base_seed_);
        procs_.reserve(num_procs_);
        for (unsigned i = 0; i < num_procs_; ++i) {
            auto p = std::make_unique<Processor>();
            p->id = i;
            p->rng = seeded_
                         ? (base_seed_ ^ (static_cast<uint64_t>(i + 1) * 0x9e3779b97f4a7c15ULL))
                         : ((static_cast<uint64_t>(steady_now_ns()) ^
                             (static_cast<uint64_t>(i + 1) * 0x9e3779b97f4a7c15ULL)) |
                            1ULL);
            if (p->rng == 0)
                p->rng = 1;
            procs_.push_back(std::move(p));
        }
    }

    ~CoroScheduler()
    {
        shutdown();
    }

    /// @brief Stops all worker and monitor threads, joins them, and resets state for re-entrant `run_main` calls.
    void shutdown()
    {
        {
            std::lock_guard lock(wake_mu_);
            stopping_.store(true, std::memory_order_release);
        }
        wake_cv_.notify_all();
        sysmon_cv_.notify_all();
        if (sysmon_.joinable())
            sysmon_.join();
        std::vector<pthread_t> to_join;
        {
            std::lock_guard lock(threads_mu_);
            to_join.swap(spawned_pthreads_);
        }
        for (pthread_t tid : to_join) {
            ::pthread_join(tid, nullptr);
        }
        {
            std::lock_guard lock(global_mu_);
            global_q_.clear();
            global_count_.store(0, std::memory_order_release);
        }
        for (auto& p : procs_) {
            std::lock_guard lock(p->mu);
            p->ring.fill(nullptr);
            p->head = 0;
            p->tail = 0;
            p->count = 0;
            p->run_next = nullptr;
            p->run_next_streak = 0;
            p->poll_ticks = 0;
            p->no_monitor_checks = 0;
            p->preempt_flag.store(0, std::memory_order_relaxed);
            p->turn_id.store(0, std::memory_order_relaxed);
            p->turn_start_ns.store(0, std::memory_order_relaxed);
            p->active_fn.store(nullptr, std::memory_order_relaxed);
            p->owned.store(false, std::memory_order_relaxed);
            p->handed_off.store(false, std::memory_order_relaxed);
            p->warned_slow.store(false, std::memory_order_relaxed);
        }
        searching_.store(0, std::memory_order_release);
        idle_workers_.store(0, std::memory_order_release);
        total_workers_.store(0, std::memory_order_release);
        active_detached_.store(0, std::memory_order_release);
        monitor_started_.store(false, std::memory_order_release);
        stopping_.store(false, std::memory_order_release);
    }

    bool is_seeded() const noexcept { return seeded_; }
    bool is_no_monitor() const noexcept { return no_monitor_; }

    /// @brief Ensures the monitor thread is running once coroutines are spawned.
    void ensure_monitor_started()
    {
        if (no_monitor_)
            return;
        if (monitor_started_.load(std::memory_order_acquire))
            return;
        std::lock_guard lock(threads_mu_);
        if (!monitor_started_.load(std::memory_order_relaxed) &&
            !stopping_.load(std::memory_order_acquire)) {
            monitor_started_.store(true, std::memory_order_release);
            sysmon_ = std::thread([this]() { sysmon_loop(); });
        }
    }

    /// @brief Pushes a ready coroutine onto the local P (if attached) or global queue.
    void schedule(SlangTask* task, bool prefer_global = false)
    {
        ensure_monitor_started();
        Processor* p = tl_proc;
        if (p != nullptr && !prefer_global && !p->handed_off.load(std::memory_order_acquire)) {
            if (!seeded_ && p->run_next == nullptr && p->run_next_streak < kMaxRunNextStreak) {
                p->run_next = task;
                maybe_wake_worker();
                return;
            }
            SlangTask* displaced = task;
            if (!seeded_ && p->run_next != nullptr) {
                displaced = p->run_next;
                p->run_next = task;
            }
            std::vector<SlangTask*> overflow;
            {
                std::lock_guard lock(p->mu);
                if (!p->push_local_locked(displaced)) {
                    // Move half of local queue + displaced to global queue.
                    const std::size_t half = kLocalQueueCap / 2;
                    overflow.reserve(half + 1);
                    for (std::size_t i = 0; i < half; ++i) {
                        overflow.push_back(p->ring[p->head]);
                        p->head = (p->head + 1U) % kLocalQueueCap;
                        --p->count;
                    }
                    overflow.push_back(displaced);
                }
            }
            if (!overflow.empty()) {
                std::lock_guard glock(global_mu_);
                for (SlangTask* x : overflow)
                    global_q_.push_back(x);
                global_count_.fetch_add(overflow.size(), std::memory_order_release);
            }
            maybe_wake_worker();
            return;
        }
        {
            std::lock_guard glock(global_mu_);
            global_q_.push_back(task);
            global_count_.fetch_add(1, std::memory_order_release);
        }
        maybe_wake_worker();
    }

    /// @brief Runs `main` as the first coroutine on the main thread acting as Worker 0.
    void run_main(SlangTask* main_frame)
    {
        Processor* p = acquire_proc_for_main();
        tl_proc = p;
        main_frame->ref_count.store(2, std::memory_order_relaxed);
        main_frame->cancel_root = &main_frame->state;
        SlangTask* cur = main_frame;

        while (true) {
            if (cur != nullptr) {
                cur = step_trampoline(p, cur);
                if (cur != nullptr)
                    continue;
            }
            if (main_frame->waiter.load(std::memory_order_acquire) == kWaiterDone)
                break;
            if (p == nullptr) {
                p = try_acquire_any_proc();
                tl_proc = p;
                if (p == nullptr) {
                    wait_for_main_done(main_frame);
                    break;
                }
            }
            cur = find_work(p);
            if (cur == nullptr) {
                // Sleep briefly until either main finishes or work arrives.
                std::unique_lock lock(wake_mu_);
                if (main_frame->waiter.load(std::memory_order_acquire) == kWaiterDone)
                    break;
                if (has_any_work_hint(p))
                    continue;
                idle_workers_.fetch_add(1, std::memory_order_acq_rel);
                wake_cv_.wait(lock, [this, main_frame, p]() {
                    return main_frame->waiter.load(std::memory_order_acquire) == kWaiterDone ||
                           global_count_.load(std::memory_order_acquire) > 0 ||
                           has_local_work(p) ||
                           stopping_.load(std::memory_order_acquire);
                });
                idle_workers_.fetch_sub(1, std::memory_order_acq_rel);
            }
        }
        if (p != nullptr) {
            release_proc(p);
            tl_proc = nullptr;
        }
        release_task(main_frame);
        shutdown();
    }

    /// @brief Hands off the current thread's Processor before a blocking syscall.
    void enter_blocking()
    {
        Processor* p = tl_proc;
        if (p == nullptr)
            return;
        // Move run_next into local ring so the spare worker picks it up.
        if (p->run_next != nullptr) {
            SlangTask* rn = p->run_next;
            p->run_next = nullptr;
            bool pushed = false;
            {
                std::lock_guard lock(p->mu);
                pushed = p->push_local_locked(rn);
            }
            if (!pushed) {
                std::lock_guard glock(global_mu_);
                global_q_.push_back(rn);
                global_count_.fetch_add(1, std::memory_order_release);
            }
        }
        tl_proc = nullptr;
        p->handed_off.store(false, std::memory_order_release);
        p->turn_start_ns.store(0, std::memory_order_release);
        p->owned.store(false, std::memory_order_release);
        wake_or_spawn_worker(true);
    }

    /// @brief Re-acquires a free Processor after a blocking syscall completes.
    void exit_blocking()
    {
        if (tl_proc != nullptr)
            return;
        if (Processor* p = try_acquire_any_proc()) {
            tl_proc = p;
        }
    }

    /// @brief Blocks an OS thread waiting on @p task (when called outside a coroutine).
    void os_wait_task(SlangTask* task)
    {
        uintptr_t expected = kWaiterNone;
        if (task->waiter.compare_exchange_strong(
                expected, kWaiterOsThread, std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            std::unique_lock lock(os_wait_mu_);
            os_wait_cv_.wait(lock, [task]() {
                return task->waiter.load(std::memory_order_acquire) == kWaiterDone;
            });
        }
    }

    void note_detached_start() noexcept
    {
        active_detached_.fetch_add(1, std::memory_order_acq_rel);
    }

    void wait_detached_idle()
    {
        std::unique_lock lock(idle_mu_);
        idle_cv_.wait(lock, [this]() {
            return active_detached_.load(std::memory_order_acquire) == 0;
        });
    }

    void notify_main_waiters()
    {
        {
            std::lock_guard lock(wake_mu_);
        }
        wake_cv_.notify_all();
    }

private:
    struct ThreadStartArg {
        CoroScheduler* self;
    };

    static void* pthread_entry(void* raw)
    {
        auto* arg = static_cast<ThreadStartArg*>(raw);
        CoroScheduler* self = arg->self;
        delete arg;
        self->worker_loop();
        return nullptr;
    }

    void spawn_os_worker()
    {
        std::lock_guard lock(threads_mu_);
        if (stopping_.load(std::memory_order_acquire))
            return;
        const std::size_t current_threads = spawned_pthreads_.size() + 1U;
        if (max_threads_ > 0 && current_threads >= max_threads_) {
            const char* blocker = find_blocking_fn_name();
            std::string msg = "exceeded SLANG_MAX_THREADS (" +
                              std::to_string(max_threads_) + ")";
            if (blocker != nullptr) {
                msg += " while blocked in ";
                msg += blocker;
            }
            slang_rt_panic("RT0003", msg.c_str());
        }
        pthread_attr_t attr;
        ::pthread_attr_init(&attr);
        if (worker_stack_bytes_ > 0) {
            const std::size_t min_stack = 64U * 1024U;
            ::pthread_attr_setstacksize(
                &attr, std::max(worker_stack_bytes_, min_stack));
        }
        pthread_t tid{};
        auto* arg = new ThreadStartArg{.self = this};
        const int rc = ::pthread_create(&tid, &attr, &CoroScheduler::pthread_entry, arg);
        ::pthread_attr_destroy(&attr);
        if (rc != 0) {
            delete arg;
            return;
        }
        spawned_pthreads_.push_back(tid);
        total_workers_.fetch_add(1, std::memory_order_acq_rel);
    }

    const char* find_blocking_fn_name() const noexcept
    {
        for (const auto& p : procs_) {
            if (const char* name = p->active_fn.load(std::memory_order_acquire))
                return name;
        }
        return nullptr;
    }

    Processor* acquire_proc_for_main()
    {
        for (auto& p : procs_) {
            bool expected = false;
            if (p->owned.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
                p->handed_off.store(false, std::memory_order_release);
                p->warned_slow.store(false, std::memory_order_release);
                p->turn_start_ns.store(0, std::memory_order_release);
                return p.get();
            }
        }
        return procs_[0].get();
    }

    Processor* try_acquire_any_proc() noexcept
    {
        for (auto& p : procs_) {
            bool expected = false;
            if (p->owned.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
                p->handed_off.store(false, std::memory_order_release);
                p->warned_slow.store(false, std::memory_order_release);
                p->turn_start_ns.store(0, std::memory_order_release);
                return p.get();
            }
        }
        return nullptr;
    }

    void release_proc(Processor* p) noexcept
    {
        if (p == nullptr)
            return;
        if (p->run_next != nullptr) {
            SlangTask* rn = p->run_next;
            p->run_next = nullptr;
            bool pushed = false;
            {
                std::lock_guard lock(p->mu);
                pushed = p->push_local_locked(rn);
            }
            if (!pushed) {
                std::lock_guard glock(global_mu_);
                global_q_.push_back(rn);
                global_count_.fetch_add(1, std::memory_order_release);
            }
        }
        p->turn_start_ns.store(0, std::memory_order_release);
        p->active_fn.store(nullptr, std::memory_order_release);
        p->handed_off.store(false, std::memory_order_release);
        p->owned.store(false, std::memory_order_release);
    }

    static bool has_local_work(Processor* p)
    {
        if (p == nullptr)
            return false;
        if (p->run_next != nullptr)
            return true;
        std::lock_guard lock(p->mu);
        return p->count > 0;
    }

    bool has_any_work_hint(Processor* self)
    {
        if (global_count_.load(std::memory_order_acquire) > 0)
            return true;
        if (has_local_work(self))
            return true;
        for (const auto& p : procs_) {
            if (p.get() == self)
                continue;
            std::lock_guard lock(p->mu);
            if (p->count > 0)
                return true;
        }
        return false;
    }

    bool has_unowned_proc() const noexcept
    {
        for (const auto& p : procs_) {
            if (!p->owned.load(std::memory_order_acquire))
                return true;
        }
        return false;
    }

    void maybe_wake_worker()
    {
        if (searching_.load(std::memory_order_acquire) > 0)
            return;
        wake_or_spawn_worker(false);
    }

    void wake_or_spawn_worker(bool force_spare)
    {
        if (idle_workers_.load(std::memory_order_acquire) > 0) {
            std::lock_guard lock(wake_mu_);
            wake_cv_.notify_one();
            return;
        }
        if (force_spare || has_unowned_proc()) {
            // In single-worker no-monitor mode, do not spawn background workers
            // unless forced by a blocking syscall handoff.
            if (!force_spare && num_procs_ <= 1 && no_monitor_)
                return;
            spawn_os_worker();
        }
    }

    void wait_for_main_done(SlangTask* main_frame)
    {
        std::unique_lock lock(wake_mu_);
        wake_cv_.wait(lock, [main_frame]() {
            return main_frame->waiter.load(std::memory_order_acquire) == kWaiterDone;
        });
    }

    SlangTask* pop_global()
    {
        std::lock_guard lock(global_mu_);
        if (global_q_.empty())
            return nullptr;
        SlangTask* t = global_q_.front();
        global_q_.pop_front();
        global_count_.fetch_sub(1, std::memory_order_release);
        return t;
    }

    SlangTask* find_work(Processor* p)
    {
        ++p->poll_ticks;
        // Periodically poll the global queue for fairness.
        if ((p->poll_ticks % kGlobalPollStride) == 0 &&
            global_count_.load(std::memory_order_acquire) > 0) {
            if (SlangTask* g = pop_global()) {
                p->run_next_streak = 0;
                return g;
            }
        }
        // Check `run_next` slot first (max 3 consecutive).
        if (p->run_next != nullptr && p->run_next_streak < kMaxRunNextStreak) {
            SlangTask* t = p->run_next;
            p->run_next = nullptr;
            ++p->run_next_streak;
            return t;
        }
        p->run_next_streak = 0;
        // Pop from own local deque.
        {
            std::lock_guard lock(p->mu);
            if (SlangTask* t = p->pop_local_locked(seeded_))
                return t;
        }
        if (p->run_next != nullptr) {
            SlangTask* t = p->run_next;
            p->run_next = nullptr;
            return t;
        }
        // Try global queue.
        if (global_count_.load(std::memory_order_acquire) > 0) {
            if (SlangTask* g = pop_global())
                return g;
        }
        // Work-stealing from a random victim, capped at half of busy workers searching.
        if (num_procs_ <= 1)
            return nullptr;
        const uint32_t limit = std::max<uint32_t>(1, num_procs_ / 2);
        uint32_t cur_search = searching_.load(std::memory_order_acquire);
        bool entered = false;
        while (cur_search < limit) {
            if (searching_.compare_exchange_weak(
                    cur_search, cur_search + 1, std::memory_order_acq_rel)) {
                entered = true;
                break;
            }
        }
        if (!entered)
            return nullptr;

        SlangTask* stolen_first = nullptr;
        std::vector<SlangTask*> batch;
        const unsigned start = static_cast<unsigned>(xorshift64(p->rng) % num_procs_);
        for (unsigned off = 0; off < num_procs_; ++off) {
            const unsigned vid = (start + off) % num_procs_;
            if (vid == p->id)
                continue;
            if (procs_[vid]->steal_half_into(batch) > 0) {
                stolen_first = batch.back();
                batch.pop_back();
                if (!batch.empty()) {
                    std::lock_guard lock(p->mu);
                    for (SlangTask* x : batch) {
                        if (!p->push_local_locked(x)) {
                            std::lock_guard glock(global_mu_);
                            global_q_.push_back(x);
                            global_count_.fetch_add(1, std::memory_order_release);
                        }
                    }
                }
                break;
            }
        }
        searching_.fetch_sub(1, std::memory_order_acq_rel);
        return stolen_first;
    }

    void complete_root_task(Processor* p, SlangTask* task)
    {
        task->state.fetch_or(kStateDone, std::memory_order_release);
        const uintptr_t w =
            task->waiter.exchange(kWaiterDone, std::memory_order_acq_rel);
        if (w == kWaiterOsThread) {
            {
                std::lock_guard lock(os_wait_mu_);
            }
            os_wait_cv_.notify_all();
        } else if (w != kWaiterNone && w != kWaiterDone) {
            auto* waiter = reinterpret_cast<SlangTask*>(w);
            waiter->action_ptr.store(nullptr, std::memory_order_release);
            schedule(waiter);
        }
        const bool is_detached =
            (task->state.load(std::memory_order_acquire) & kStateDetached) != 0;
        notify_main_waiters();
        (void)p;
        release_task(task);
        if (is_detached) {
            if (active_detached_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                std::lock_guard lock(idle_mu_);
                idle_cv_.notify_all();
            }
        }
    }

    /// @brief Executes one resume step of @p cur and dispatches its post-suspend action.
    /// @return Next coroutine to run immediately on this trampoline, or `nullptr`.
    SlangTask* step_trampoline(Processor*& p, SlangTask* cur)
    {
        if ((cur->state.load(std::memory_order_acquire) & kStateLegacy) != 0) {
            auto* leg = static_cast<LegacyTask*>(cur);
            if ((leg->state.load(std::memory_order_acquire) & kStateCancelled) == 0 &&
                leg->entry != nullptr) {
                slang::rt::set_coroutine_start(leg->spawned_at);
                leg->result_word = leg->entry(leg->env);
                slang::rt::set_coroutine_start(0);
                leg->state.fetch_or(kStateHasResult, std::memory_order_release);
            } else if (leg->env_dtor != nullptr && leg->env != nullptr) {
                leg->env_dtor(leg->env);
            }
            complete_root_task(p, leg);
            return nullptr;
        }

        if (p != nullptr) {
            p->preempt_flag.store(0, std::memory_order_relaxed);
            p->active_fn.store(cur->fn_name, std::memory_order_release);
            p->turn_start_ns.store(steady_now_ns(), std::memory_order_release);
            p->turn_id.fetch_add(1, std::memory_order_release);
            p->warned_slow.store(false, std::memory_order_release);
        }
        cur->suspend_op = kSuspendNone;
        tl_running_task = cur;
        slang::rt::set_coroutine_start(cur->spawned_at);
        slang::rt::swap_trace_stack(cur->trace_stack);

        auto hdl = std::coroutine_handle<>::from_address(cur->hdl);
        hdl.resume();

        slang::rt::swap_trace_stack(cur->trace_stack);
        slang::rt::set_coroutine_start(0);
        tl_running_task = nullptr;
        if (p != nullptr) {
            p->turn_start_ns.store(0, std::memory_order_release);
            p->active_fn.store(nullptr, std::memory_order_release);
        }

        // If sysmon handed our Processor off while we ran a slow plain helper,
        // detach cleanly and push continuation back to the global queue.
        const bool lost_proc =
            p != nullptr && p->handed_off.load(std::memory_order_acquire);
        if (lost_proc) {
            tl_proc = nullptr;
            p = nullptr;
        }

        if (hdl.done()) {
            if (cur->parent != nullptr) {
                SlangTask* parent = cur->parent;
                if (lost_proc) {
                    schedule(parent, true);
                    return nullptr;
                }
                return parent;
            }
            complete_root_task(p, cur);
            return nullptr;
        }

        switch (cur->suspend_op) {
        case kSuspendYield: {
            slang_rt_profile_record_coro_yield();
            schedule(cur, lost_proc);
            return nullptr;
        }
        case kSuspendCallChild: {
            SlangTask* child = cur->action_ptr.exchange(nullptr, std::memory_order_acq_rel);
            if (lost_proc) {
                schedule(child, true);
                return nullptr;
            }
            return child;
        }
        case kSuspendWaitTask: {
            SlangTask* target = cur->action_ptr.load(std::memory_order_acquire);
            if (target == nullptr)
                return lost_proc ? (schedule(cur, true), nullptr) : cur;
            // Propagate cancellation if caller is already cancelled.
            if (cur->cancel_root != nullptr &&
                (cur->cancel_root->load(std::memory_order_acquire) & kStateCancelled) != 0 &&
                cur->drop_depth == 0) {
                propagate_cancel(target);
            }
            uintptr_t expected = kWaiterNone;
            if (target->waiter.compare_exchange_strong(
                    expected, reinterpret_cast<uintptr_t>(cur),
                    std::memory_order_acq_rel, std::memory_order_acquire)) {
                return nullptr;
            }
            // Target already completed!
            cur->action_ptr.store(nullptr, std::memory_order_release);
            return lost_proc ? (schedule(cur, true), nullptr) : cur;
        }
        case kSuspendCancelTask: {
            SlangTask* target = cur->action_ptr.load(std::memory_order_acquire);
            if (target == nullptr)
                return lost_proc ? (schedule(cur, true), nullptr) : cur;
            propagate_cancel(target);
            uintptr_t expected = kWaiterNone;
            if (target->waiter.compare_exchange_strong(
                    expected, reinterpret_cast<uintptr_t>(cur),
                    std::memory_order_acq_rel, std::memory_order_acquire)) {
                return nullptr;
            }
            cur->action_ptr.store(nullptr, std::memory_order_release);
            return lost_proc ? (schedule(cur, true), nullptr) : cur;
        }
        default:
            // Unexpected suspend without op; reschedule safely.
            schedule(cur, true);
            return nullptr;
        }
    }

    void worker_loop()
    {
        slang_rt_stack_watch();
        tl_is_worker_thread = true;
        Processor* p = nullptr;
        while (!stopping_.load(std::memory_order_acquire)) {
            if (p == nullptr) {
                p = try_acquire_any_proc();
                tl_proc = p;
            }
            if (p != nullptr) {
                SlangTask* cur = find_work(p);
                while (cur != nullptr) {
                    cur = step_trampoline(p, cur);
                    if (cur == nullptr && p != nullptr)
                        cur = find_work(p);
                }
                if (p != nullptr) {
                    release_proc(p);
                    tl_proc = nullptr;
                    p = nullptr;
                }
            }
            // Park in the idle worker pool until work arrives or shutdown.
            std::unique_lock lock(wake_mu_);
            if (stopping_.load(std::memory_order_acquire))
                break;
            if (global_count_.load(std::memory_order_acquire) > 0 && has_unowned_proc())
                continue;
            bool any_local = false;
            for (const auto& pr : procs_) {
                if (!pr->owned.load(std::memory_order_acquire)) {
                    std::lock_guard plock(pr->mu);
                    if (pr->count > 0) {
                        any_local = true;
                        break;
                    }
                }
            }
            if (any_local)
                continue;
            idle_workers_.fetch_add(1, std::memory_order_acq_rel);
            wake_cv_.wait(lock);
            idle_workers_.fetch_sub(1, std::memory_order_acq_rel);
        }
        if (p != nullptr) {
            release_proc(p);
            tl_proc = nullptr;
        }
        tl_is_worker_thread = false;
    }

    void sysmon_loop()
    {
        std::unique_lock lock(sysmon_mu_);
        while (!stopping_.load(std::memory_order_acquire)) {
            sysmon_cv_.wait_for(lock, std::chrono::milliseconds(10));
            if (stopping_.load(std::memory_order_acquire))
                break;
            const int64_t now = steady_now_ns();
            for (auto& p : procs_) {
                if (!p->owned.load(std::memory_order_acquire))
                    continue;
                const int64_t start = p->turn_start_ns.load(std::memory_order_acquire);
                if (start == 0)
                    continue;
                const int64_t elapsed = now - start;
                if (elapsed >= kPreemptNs) {
                    p->preempt_flag.store(1, std::memory_order_relaxed);
                }
                if (elapsed >= kHandoffNs &&
                    !p->handed_off.load(std::memory_order_acquire)) {
                    // Hand off queued work on this stalled P to a spare worker.
                    std::vector<SlangTask*> drained;
                    {
                        std::lock_guard plock(p->mu);
                        while (p->count > 0) {
                            drained.push_back(p->ring[p->head]);
                            p->head = (p->head + 1U) % kLocalQueueCap;
                            --p->count;
                        }
                    }
                    if (!drained.empty()) {
                        std::lock_guard glock(global_mu_);
                        for (SlangTask* x : drained)
                            global_q_.push_back(x);
                        global_count_.fetch_add(drained.size(), std::memory_order_release);
                    }
                    if (!drained.empty() ||
                        global_count_.load(std::memory_order_acquire) > 0) {
                        p->handed_off.store(true, std::memory_order_release);
                        p->owned.store(false, std::memory_order_release);
                        wake_or_spawn_worker(true);
                    }
                }
#ifndef NDEBUG
                if (elapsed >= kSlowWarnNs &&
                    !p->warned_slow.exchange(true, std::memory_order_acq_rel)) {
                    const char* fn = p->active_fn.load(std::memory_order_acquire);
                    std::fprintf(stderr,
                                 "warning: coroutine ran >1s without yielding in %s\n",
                                 fn != nullptr ? fn : "<unknown>");
                }
#endif
            }
        }
    }

    unsigned num_procs_ = 1;
    std::size_t max_threads_ = 10000;
    std::size_t worker_stack_bytes_ = 0;
    bool no_monitor_ = false;
    bool seeded_ = false;
    uint64_t base_seed_ = 0;

    std::vector<std::unique_ptr<Processor>> procs_;
    std::mutex global_mu_;
    std::deque<SlangTask*> global_q_;
    std::atomic<std::size_t> global_count_{0};

    std::atomic<uint32_t> searching_{0};
    std::atomic<uint32_t> idle_workers_{0};
    std::atomic<uint32_t> total_workers_{0};
    std::atomic<bool> stopping_{false};
    std::atomic<bool> monitor_started_{false};

    std::mutex wake_mu_;
    std::condition_variable wake_cv_;
    std::mutex sysmon_mu_;
    std::condition_variable sysmon_cv_;
    std::thread sysmon_;

    std::mutex threads_mu_;
    std::vector<pthread_t> spawned_pthreads_;

    std::mutex os_wait_mu_;
    std::condition_variable os_wait_cv_;

    std::atomic<std::size_t> active_detached_{0};
    std::mutex idle_mu_;
    std::condition_variable idle_cv_;
};

std::atomic<bool> g_scheduler_created{false};

CoroScheduler& scheduler()
{
    static CoroScheduler sched;
    g_scheduler_created.store(true, std::memory_order_release);
    return sched;
}

} // namespace

extern "C" {

void* slang_rt_coro_alloc(size_t size)
{
    return tl_frame_pool.alloc(size);
}

void slang_rt_coro_free(void* ptr, size_t size)
{
    tl_frame_pool.dealloc(ptr, size);
}

void slang_rt_coro_init_frame(void* frame, void* hdl, uint32_t frame_size,
                              const char* fn_name)
{
    auto* t = static_cast<SlangTask*>(frame);
    t->hdl = hdl;
    t->parent = nullptr;
    t->action_ptr.store(nullptr, std::memory_order_relaxed);
    t->waiter.store(kWaiterNone, std::memory_order_relaxed);
    t->result_word = 0;
    t->result_dtor = nullptr;
    t->spawned_at = 0;
    t->cancel_root = &t->state;
    t->fn_name = fn_name;
    t->trace_stack = nullptr;
    t->state.store(0, std::memory_order_relaxed);
    t->ref_count.store(1, std::memory_order_relaxed);
    t->frame_size = frame_size;
    t->suspend_op = kSuspendNone;
    t->drop_depth = 0;
}

SlangTask* slang_rt_coro_spawn_frame(void* frame)
{
    auto* task = static_cast<SlangTask*>(frame);
    task->ref_count.store(2, std::memory_order_relaxed);
    task->cancel_root = &task->state;
    task->spawned_at =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - 1;
    slang_rt_profile_record_coro_spawn();
    scheduler().schedule(task);
    return task;
}

void slang_rt_coro_run_main(void* frame)
{
    auto* main_task = static_cast<SlangTask*>(frame);
    scheduler().run_main(main_task);
}

void slang_rt_coro_shutdown(void)
{
    if (g_scheduler_created.load(std::memory_order_acquire))
        scheduler().shutdown();
}

void slang_rt_coro_prep_yield(void* frame)
{
    static_cast<SlangTask*>(frame)->suspend_op = kSuspendYield;
}

void slang_rt_coro_prep_call(void* frame, void* child)
{
    auto* parent = static_cast<SlangTask*>(frame);
    auto* callee = static_cast<SlangTask*>(child);
    callee->parent = parent;
    callee->cancel_root = parent->cancel_root;
    callee->spawned_at = parent->spawned_at;
    parent->action_ptr.store(callee, std::memory_order_release);
    parent->suspend_op = kSuspendCallChild;
}

int32_t slang_rt_coro_prep_wait(void* frame, SlangTask* task)
{
    if (task == nullptr)
        return 1;
    if (task->waiter.load(std::memory_order_acquire) == kWaiterDone)
        return 1;
    auto* caller = static_cast<SlangTask*>(frame);
    caller->action_ptr.store(task, std::memory_order_release);
    caller->suspend_op = kSuspendWaitTask;
    return 0;
}

int32_t slang_rt_coro_prep_cancel(void* frame, SlangTask* task)
{
    if (task == nullptr)
        return 1;
    propagate_cancel(task);
    if (task->waiter.load(std::memory_order_acquire) == kWaiterDone)
        return 1;
    auto* caller = static_cast<SlangTask*>(frame);
    caller->action_ptr.store(task, std::memory_order_release);
    caller->suspend_op = kSuspendCancelTask;
    return 0;
}

int64_t slang_rt_coro_finish_wait(SlangTask* task, int32_t take_result,
                                  int32_t* out_has_result)
{
    if (task == nullptr) {
        if (out_has_result != nullptr)
            *out_has_result = 0;
        return 0;
    }
    const uint32_t st = task->state.load(std::memory_order_acquire);
    const bool has_res = (st & kStateHasResult) != 0;
    if (out_has_result != nullptr)
        *out_has_result = has_res ? 1 : 0;
    if (take_result != 0 && has_res)
        task->state.fetch_or(kStateResultTaken, std::memory_order_release);
    const int64_t word = task->result_word;
    release_task(task);
    return word;
}

void slang_rt_coro_finish_cancel(SlangTask* task)
{
    release_task(task);
}

int32_t slang_rt_coro_is_cancelled(const void* frame)
{
    const auto* t = static_cast<const SlangTask*>(frame);
    if (t == nullptr || t->drop_depth > 0 || t->cancel_root == nullptr)
        return 0;
    return (t->cancel_root->load(std::memory_order_acquire) & kStateCancelled) != 0
               ? 1
               : 0;
}

void slang_rt_coro_drop_enter(void* frame)
{
    if (frame != nullptr)
        ++static_cast<SlangTask*>(frame)->drop_depth;
}

void slang_rt_coro_drop_exit(void* frame)
{
    if (frame != nullptr) {
        auto* t = static_cast<SlangTask*>(frame);
        if (t->drop_depth > 0)
            --t->drop_depth;
    }
}

void slang_rt_coro_mark_result(void* frame, int64_t word, int32_t has_result)
{
    auto* t = static_cast<SlangTask*>(frame);
    t->result_word = word;
    if (has_result != 0)
        t->state.fetch_or(kStateHasResult, std::memory_order_release);
}

int32_t slang_rt_coro_should_yield(const void* frame)
{
    if (slang_rt_coro_is_cancelled(frame) != 0)
        return 1;
    Processor* p = tl_proc;
    if (p == nullptr)
        return 0;
    if (p->preempt_flag.load(std::memory_order_relaxed) != 0)
        return 1;
    auto& sched = scheduler();
    if (sched.is_seeded()) {
        if ((xorshift64(p->rng) & 7U) == 0)
            return 1;
    }
    if (sched.is_no_monitor()) {
        if ((++p->no_monitor_checks & 63U) == 0) {
            const int64_t start = p->turn_start_ns.load(std::memory_order_relaxed);
            if (start != 0 && steady_now_ns() - start >= kPreemptNs) {
                p->preempt_flag.store(1, std::memory_order_relaxed);
                return 1;
            }
        }
    }
    return 0;
}

const uint8_t* slang_rt_coro_preempt_flag(void)
{
    Processor* p = tl_proc;
    if (p == nullptr)
        return reinterpret_cast<const uint8_t*>(&g_dummy_preempt_flag);
    return reinterpret_cast<const uint8_t*>(&p->preempt_flag);
}

void slang_rt_coro_enter_blocking(void)
{
    if (g_scheduler_created.load(std::memory_order_acquire) && tl_proc != nullptr)
        scheduler().enter_blocking();
}

void slang_rt_coro_exit_blocking(void)
{
    if (g_scheduler_created.load(std::memory_order_acquire) && tl_proc == nullptr &&
        tl_running_task != nullptr)
        scheduler().exit_blocking();
}

SlangTask* slang_rt_task_spawn(SlangTaskEntry entry, void* env)
{
    auto* task = new LegacyTask{};
    task->entry = entry;
    task->env = env;
    task->state.store(kStateLegacy, std::memory_order_relaxed);
    task->ref_count.store(2, std::memory_order_relaxed);
    task->cancel_root = &task->state;
    task->spawned_at =
        reinterpret_cast<std::uintptr_t>(__builtin_return_address(0)) - 1;
    slang_rt_profile_record_coro_spawn();
    scheduler().schedule(task);
    return task;
}

int64_t slang_rt_task_wait(SlangTask* task)
{
    if (task == nullptr)
        return 0;
    scheduler().os_wait_task(task);
    const int64_t res = task->result_word;
    release_task(task);
    return res;
}

void slang_rt_task_set_env_dtor(SlangTask* task, void (*dtor)(void* env))
{
    if (task != nullptr &&
        (task->state.load(std::memory_order_relaxed) & kStateLegacy) != 0)
        static_cast<LegacyTask*>(task)->env_dtor = dtor;
}

void slang_rt_task_set_result_dtor(SlangTask* task, SlangWordDtor dtor)
{
    if (task != nullptr)
        task->result_dtor = dtor;
}

int64_t slang_rt_task_take(SlangTask* task)
{
    if (task == nullptr)
        return 0;
    scheduler().os_wait_task(task);
    task->state.fetch_or(kStateResultTaken, std::memory_order_release);
    const int64_t word = task->result_word;
    release_task(task);
    return word;
}

int32_t slang_rt_task_is_done(const SlangTask* task)
{
    if (task == nullptr)
        return 1;
    return task->waiter.load(std::memory_order_acquire) == kWaiterDone ? 1 : 0;
}

void slang_rt_task_cancel(SlangTask* task)
{
    if (task == nullptr)
        return;
    propagate_cancel(task);
    scheduler().os_wait_task(task);
    release_task(task);
}

void slang_rt_task_detach(SlangTask* task)
{
    if (task == nullptr)
        return;
    const uint32_t prev =
        task->state.fetch_or(kStateDetached, std::memory_order_acq_rel);
    if ((prev & kStateDone) == 0 && (prev & kStateDetached) == 0) {
        scheduler().note_detached_start();
        // Re-check DONE in case task completed concurrently before note_detached_start.
        if (task->waiter.load(std::memory_order_acquire) == kWaiterDone) {
            // Task already finished and did not see kStateDetached if it checked earlier.
            // Wait: complete_root_task sets kStateDone BEFORE checking kStateDetached,
            // so `prev & kStateDone == 0` guarantees complete_root_task will see kStateDetached!
        }
    }
    release_task(task);
}

void slang_rt_task_drop(SlangTask* task)
{
    if (task == nullptr)
        return;
    const uint32_t st = task->state.load(std::memory_order_acquire);
    if ((st & kStateDetached) == 0) {
        propagate_cancel(task);
        scheduler().os_wait_task(task);
    }
    release_task(task);
}

void slang_rt_tasks_finish(void)
{
    if (g_scheduler_created.load(std::memory_order_acquire))
        scheduler().wait_detached_idle();
}

} // extern "C"
/// @endcond
