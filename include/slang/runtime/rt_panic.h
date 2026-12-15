/// @file
/// @brief Panics and traps.

#ifndef SLANG_RUNTIME_RT_PANIC_H
#define SLANG_RUNTIME_RT_PANIC_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Installs a custom trap callback (used by unit tests to intercept runtime traps).
/// @param cb Callback function, or `NULL` to restore default stderr + abort behavior.
void slang_rt_set_trap_handler(SlangTrapCallback cb);

/// @brief Reports a fatal runtime panic with code and message.
/// @param code Short diagnostic code (e.g. `"RT0001"`).
/// @param message Human-readable error message.
void slang_rt_panic(const char* code, const char* message);

/// @brief Traps on stale generational region pointer dereference (`expected_gen != actual_gen`).
/// @param expected_gen Expected 56-bit generation from the fat pointer.
/// @param actual_gen Current 56-bit generation read from SlangRegionHeader.
void slang_rt_trap_stale_ref(uint64_t expected_gen, uint64_t actual_gen);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_PANIC_H
