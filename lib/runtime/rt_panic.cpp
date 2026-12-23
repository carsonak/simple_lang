/// @file
/// @brief Runtime trap and panic handling for `slang_rt`.

#include "slang/runtime/rt_panic.h"

#include "rt_trace.hpp"

#include "slang/runtime/rt_string.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>

namespace {
std::atomic<SlangTrapCallback> g_trap_handler{nullptr};
} // namespace

// Documented in rt_panic.h.
/// @cond
extern "C" {

void slang_rt_set_trap_handler(SlangTrapCallback cb) {
  g_trap_handler.store(cb, std::memory_order_release);
}

void slang_rt_panic(const char* code, const char* message) {
  if (auto cb = g_trap_handler.load(std::memory_order_acquire)) {
    cb(code, message);
    return;
  }
  // What was printed comes before the message; the program stops anyhow.
  (void)slang_rt_stdout_flush();
  std::fprintf(stderr, "panic[%s]: %s\n", code, message);
  slang::rt::print_trace(stderr);
  std::abort();
}

void slang_rt_trap_stale_ref(uint64_t expected_gen, uint64_t actual_gen) {
  const std::string msg =
      std::format("stale generational region pointer dereference (expected gen {}, got {})",
                  expected_gen, actual_gen);
  slang_rt_panic("RT0002", msg.c_str());
}

} // extern "C"
/// @endcond

#if defined(SLANG_SANITIZED_RUNTIME)
// The sanitizers call these; their documentation describes them.
/// @cond
extern "C" {

// Settings of programs built with --asan or --race; ASAN_OPTIONS and TSAN_OPTIONS win over them.
// Running out of memory must reach the runtime, which stops with RT0003. They are in this file
// because the linker only takes files from the archive that something else needs.
const char* __asan_default_options();

const char* __asan_default_options() {
  return "allocator_may_return_null=1";
}

const char* __tsan_default_options();

const char* __tsan_default_options() {
  return "allocator_may_return_null=1";
}

} // extern "C"
/// @endcond
#endif
