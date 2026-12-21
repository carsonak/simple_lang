/// @file
/// @brief Runtime telemetry counters (`--count`) and function entry/exit tracing (`--instrument-functions`).

#include "slang/runtime/rt_profile.h"

#include "rt_trace.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

std::atomic<uint32_t> g_profile_flags{0};
std::atomic<uint64_t> g_alloc_count{0};
std::atomic<uint64_t> g_alloc_bytes{0};
std::atomic<uint64_t> g_region_creates{0};
std::atomic<uint64_t> g_region_slabs{0};
std::atomic<uint64_t> g_region_drops{0};
std::atomic<uint64_t> g_region_peak_bytes{0};
std::atomic<uint64_t> g_coro_spawns{0};
std::atomic<uint64_t> g_coro_yields{0};

struct TraceStats {
    uint64_t calls = 0;
    uint64_t total_ns = 0;
};

struct TraceFrame {
    const char* fn_name = nullptr;
    std::chrono::steady_clock::time_point start{};
};

std::mutex& trace_mutex()
{
    static std::mutex mu;
    return mu;
}

std::unordered_map<std::string, TraceStats>& trace_map()
{
    static std::unordered_map<std::string, TraceStats> m;
    return m;
}

thread_local void** tl_coro_trace_slot = nullptr;
thread_local std::vector<TraceFrame> tl_default_trace_stack;

std::vector<TraceFrame>& active_trace_stack()
{
    if (tl_coro_trace_slot != nullptr) {
        if (*tl_coro_trace_slot == nullptr)
            *tl_coro_trace_slot = new std::vector<TraceFrame>();
        return *static_cast<std::vector<TraceFrame>*>(*tl_coro_trace_slot);
    }
    return tl_default_trace_stack;
}

void update_max(std::atomic<uint64_t>& target, uint64_t val) noexcept
{
    uint64_t cur = target.load(std::memory_order_relaxed);
    while (val > cur && !target.compare_exchange_weak(
                            cur, val, std::memory_order_relaxed)) {
    }
}

std::string json_escape(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(static_cast<char>(c));
        } else if (c == '\n') {
            out += "\\n";
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

} // namespace

/// @cond
extern "C" {

void slang_rt_profile_enable(uint32_t flags)
{
    static std::once_flag once;
    std::call_once(once, []() { std::atexit(slang_rt_profile_flush); });
    g_profile_flags.fetch_or(flags, std::memory_order_relaxed);
}

void slang_rt_profile_record_alloc(uint64_t bytes)
{
    if ((g_profile_flags.load(std::memory_order_relaxed) &
         SLANG_PROFILE_ALLOC) == 0U) {
        return;
    }
    g_alloc_count.fetch_add(1, std::memory_order_relaxed);
    g_alloc_bytes.fetch_add(bytes, std::memory_order_relaxed);
}

void slang_rt_profile_record_region_create(void)
{
    if ((g_profile_flags.load(std::memory_order_relaxed) &
         SLANG_PROFILE_REGION) == 0U) {
        return;
    }
    g_region_creates.fetch_add(1, std::memory_order_relaxed);
}

void slang_rt_profile_record_region_slab(void)
{
    if ((g_profile_flags.load(std::memory_order_relaxed) &
         SLANG_PROFILE_REGION) == 0U) {
        return;
    }
    g_region_slabs.fetch_add(1, std::memory_order_relaxed);
}

void slang_rt_profile_record_region_drop(uint64_t peak_bytes)
{
    if ((g_profile_flags.load(std::memory_order_relaxed) &
         SLANG_PROFILE_REGION) == 0U) {
        return;
    }
    g_region_drops.fetch_add(1, std::memory_order_relaxed);
    update_max(g_region_peak_bytes, peak_bytes);
}

void slang_rt_profile_record_coro_spawn(void)
{
    if ((g_profile_flags.load(std::memory_order_relaxed) &
         SLANG_PROFILE_CORO) == 0U) {
        return;
    }
    g_coro_spawns.fetch_add(1, std::memory_order_relaxed);
}

void slang_rt_profile_record_coro_yield(void)
{
    if ((g_profile_flags.load(std::memory_order_relaxed) &
         SLANG_PROFILE_CORO) == 0U) {
        return;
    }
    g_coro_yields.fetch_add(1, std::memory_order_relaxed);
}

void slang_rt_profile_flush(void)
{
    // Without a file the numbers go to standard error, so that asking for
    // them never yields nothing.
    const char* out_path = std::getenv("SLANG_PROFILE_OUT");
    std::ofstream file;
    if (out_path != nullptr && out_path[0] != '\0') {
        file.open(out_path);
        if (!file) {
            std::fprintf(stderr, "cannot write the profile to %s\n", out_path);
            return;
        }
    }
    std::ostream& f = file.is_open() ? static_cast<std::ostream&>(file)
                                     : std::cerr;
    f << "{\n"
      << "  \"alloc_count\": " << g_alloc_count.load(std::memory_order_relaxed)
      << ",\n"
      << "  \"alloc_bytes\": " << g_alloc_bytes.load(std::memory_order_relaxed)
      << ",\n"
      << "  \"region_creates\": "
      << g_region_creates.load(std::memory_order_relaxed) << ",\n"
      << "  \"region_slabs\": "
      << g_region_slabs.load(std::memory_order_relaxed) << ",\n"
      << "  \"region_drops\": "
      << g_region_drops.load(std::memory_order_relaxed) << ",\n"
      << "  \"region_peak_bytes\": "
      << g_region_peak_bytes.load(std::memory_order_relaxed) << ",\n"
      << "  \"coro_spawns\": "
      << g_coro_spawns.load(std::memory_order_relaxed) << ",\n"
      << "  \"coro_yields\": "
      << g_coro_yields.load(std::memory_order_relaxed) << "\n"
      << "}\n";
}

void slang_rt_trace_enter(const char* fn_name)
{
    active_trace_stack().push_back(TraceFrame{
        .fn_name = fn_name != nullptr ? fn_name : "<anon>",
        .start = std::chrono::steady_clock::now(),
    });
}

void slang_rt_trace_exit(const char* fn_name)
{
    const auto now = std::chrono::steady_clock::now();
    uint64_t elapsed_ns = 0;
    const char* key_name = fn_name != nullptr ? fn_name : "<anon>";
    auto& stack = active_trace_stack();
    if (!stack.empty()) {
        const TraceFrame top = stack.back();
        stack.pop_back();
        elapsed_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(now -
                                                                 top.start)
                .count());
        if (top.fn_name != nullptr)
            key_name = top.fn_name;
    }
    std::lock_guard lock(trace_mutex());
    auto& st = trace_map()[key_name];
    st.calls += 1;
    st.total_ns += elapsed_ns;
}

void slang_rt_trace_flush(void)
{
    const char* out_path = std::getenv("SLANG_TRACE_OUT");
    if (out_path == nullptr || out_path[0] == '\0')
        return;
    std::ofstream f(out_path);
    if (!f)
        return;
    std::lock_guard lock(trace_mutex());
    f << "{\n  \"functions\": [\n";
    bool first = true;
    for (const auto& [name, st] : trace_map()) {
        if (!first)
            f << ",\n";
        first = false;
        f << "    {\"name\": \"" << json_escape(name)
          << "\", \"calls\": " << st.calls << ", \"total_ns\": " << st.total_ns
          << "}";
    }
    f << "\n  ]\n}\n";
}

} // extern "C"
/// @endcond

namespace slang::rt {

void swap_trace_stack(void*& slot) noexcept
{
    if (tl_coro_trace_slot == &slot) {
        tl_coro_trace_slot = nullptr;
    } else {
        tl_coro_trace_slot = &slot;
    }
}

void destroy_trace_stack(void* slot) noexcept
{
    delete static_cast<std::vector<TraceFrame>*>(slot);
}

} // namespace slang::rt
