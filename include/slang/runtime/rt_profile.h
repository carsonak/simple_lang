/// @file
/// @brief Counters of `--profile` and function tracing.

#ifndef SLANG_RUNTIME_RT_PROFILE_H
#define SLANG_RUNTIME_RT_PROFILE_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Bitflags for runtime telemetry categories.
enum SlangProfileFlags {
    SLANG_PROFILE_ALLOC = 1U << 0,  ///< Record allocation counts and bytes.
    SLANG_PROFILE_REGION = 1U << 1, ///< Record region create/drop/peak bytes.
    SLANG_PROFILE_CORO = 1U << 2,   ///< Record coroutine spawns and yields.
};

/// @brief Enables runtime telemetry counters matching @p flags.
/// @param flags Bitmask of SlangProfileFlags.
void slang_rt_profile_enable(uint32_t flags);

/// @brief Records a region or heap allocation of @p bytes when alloc profiling is active.
/// @param bytes Allocation size in bytes.
void slang_rt_profile_record_alloc(uint64_t bytes);

/// @brief Records creation of a Region arena when region profiling is active.
void slang_rt_profile_record_region_create(void);

/// @brief Records a slab that a Region takes from the thread pool or the
///        system, as opposed to one it kept from an earlier use.
void slang_rt_profile_record_region_slab(void);

/// @brief Records destruction or reset of a Region arena with @p peak_bytes used.
/// @param peak_bytes Bytes used in the region's active slab.
void slang_rt_profile_record_region_drop(uint64_t peak_bytes);

/// @brief Records a coroutine task spawn when coro profiling is active.
void slang_rt_profile_record_coro_spawn(void);

/// @brief Records a coroutine/select yield when coro profiling is active.
void slang_rt_profile_record_coro_yield(void);

/// @brief Flushes collected profile telemetry as JSON to `SLANG_PROFILE_OUT` (if set).
void slang_rt_profile_flush(void);

/// @brief Records entry into function @p fn_name for `--instrument-functions`.
/// @param fn_name NUL-terminated canonical function name.
void slang_rt_trace_enter(const char* fn_name);

/// @brief Records exit from function @p fn_name for `--instrument-functions`.
/// @param fn_name NUL-terminated canonical function name.
void slang_rt_trace_exit(const char* fn_name);

/// @brief Flushes per-function trace call counts and durations as JSON to `SLANG_TRACE_OUT` (if set).
void slang_rt_trace_flush(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_PROFILE_H
