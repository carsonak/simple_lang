/// @file
/// @brief Values whose type is only known by a table: closure environments, `Any` payloads, and
///        what an `Owned` of an interface holds.

#ifndef SLANG_RUNTIME_RT_SHARED_H
#define SLANG_RUNTIME_RT_SHARED_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Allocates a reference-counted box with one owner.
/// @param size Payload size in bytes.
/// @param align Alignment that the payload needs, a power of two.
/// @param destroy Destructor of the payload, or `NULL`.
/// @return Payload address.
void* slang_rt_shared_new(int64_t size, uint64_t align, void (*destroy)(void*)) SLANG_ALLOC_SIZE(1);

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

/// @brief Start of the table behind a pointer to an interface. The methods follow.
typedef struct SlangObjectTable {
  void (*drop)(void* value); ///< Destructor, or `NULL`.
  int64_t size;              ///< Size of a value in bytes.
  int64_t align;             ///< Alignment of a value in bytes.
  /// Moves what a value owns from one region into another, or `NULL`.
  void (*relocate)(void* value, void* from, void* to);
} SlangObjectTable;

/// @brief Returns the size of a value.
/// @param table Table of its type.
/// @return Bytes.
uint64_t slang_rt_object_size(const SlangObjectTable* table);

/// @brief Returns the alignment that a value needs.
/// @param table Table of its type.
/// @return Bytes, a power of two.
uint64_t slang_rt_object_align(const SlangObjectTable* table);

/// @brief Destroys a value; its memory stays.
/// @param table Table of its type.
/// @param value The value.
void slang_rt_object_drop(const SlangObjectTable* table, void* value);

/// @brief Moves what a value owns from one region into another.
/// @param table Table of its type.
/// @param value The value.
/// @param from Region that is about to end.
/// @param to Region to move to, or `NULL` for the heap.
void slang_rt_object_relocate(const SlangObjectTable* table, void* value, void* from, void* to);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_SHARED_H
