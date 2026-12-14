/// @file
/// @brief Runtime trap and panic handling for `slang_rt`.

#include "slang/runtime/runtime_abi.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>

namespace {
std::atomic<SlangTrapCallback> g_trap_handler{nullptr};
} // namespace

/// @cond
extern "C" {

void slang_rt_set_trap_handler(SlangTrapCallback cb)
{
    g_trap_handler.store(cb, std::memory_order_release);
}

void slang_rt_panic(const char* code, const char* message)
{
    const char* safe_code = code != nullptr ? code : "RT0000";
    const char* safe_msg = message != nullptr ? message : "runtime panic";
    if (auto cb = g_trap_handler.load(std::memory_order_acquire)) {
        cb(safe_code, safe_msg);
        return;
    }
    std::fprintf(stderr, "panic[%s]: %s\n", safe_code, safe_msg);
    std::abort();
}

void slang_rt_trap_stale_ref(uint64_t expected_gen, uint64_t actual_gen)
{
    const std::string msg = std::format(
        "stale generational region pointer dereference (expected gen {}, got {})",
        expected_gen, actual_gen);
    slang_rt_panic("RT0002", msg.c_str());
}

} // extern "C"
/// @endcond
