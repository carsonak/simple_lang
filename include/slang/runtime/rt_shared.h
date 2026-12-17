/// @file
/// @brief Shared boxes: closure environments and `Any` payloads.

#ifndef SLANG_RUNTIME_RT_SHARED_H
#define SLANG_RUNTIME_RT_SHARED_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Allocates a reference-counted box with one owner.
/// @param size Payload size in bytes.
/// @param destroy Destructor of the payload, or `NULL`.
/// @return Payload address, aligned for every type.
void* slang_rt_shared_new(int64_t size, void (*destroy)(void*))
    SLANG_ALLOC_SIZE(1);

/// @brief Adds an owner to a box.
/// @param payload Address from slang_rt_shared_new() (`NULL`-safe).
void slang_rt_shared_retain(void* payload);

/// @brief Removes an owner, destroying the box with its last one.
/// @param payload Address from slang_rt_shared_new() (`NULL`-safe).
void slang_rt_shared_drop(void* payload);

/// @brief Adds an owner to the payload of an `Any`.
/// @param desc Type descriptor (`NULL`-safe).
/// @param data Payload word.
void slang_rt_any_retain(const SlangTypeDesc* desc, void* data);

/// @brief Removes an owner from the payload of an `Any`.
/// @param desc Type descriptor (`NULL`-safe).
/// @param data Payload word.
void slang_rt_any_drop(const SlangTypeDesc* desc, void* data);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_SHARED_H
