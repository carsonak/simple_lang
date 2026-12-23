/// @file
/// @brief Types shared by the headers of the runtime.

#ifndef SLANG_RUNTIME_RT_TYPES_H
#define SLANG_RUNTIME_RT_TYPES_H

#include "slang/support/compiler.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief UTF-8 string slice representation (`str` of a program). Functions write one to an address
/// and never return it:
///        how a struct is returned differs between systems.
typedef struct SlangStr {
  const char* ptr; ///< Pointer to UTF-8 byte buffer (may be non-NUL-terminated).
  size_t len;      ///< Byte length of the slice.
} SlangStr;

/// @brief Opaque runtime handle to an arbitrary-precision `bigint`.
typedef struct SlangBigInt SlangBigInt;

/// @brief Opaque runtime handle to an exact arbitrary-precision `bigrat`.
typedef struct SlangBigRat SlangBigRat;

/// @brief Opaque runtime handle to a configurable-precision `bigfloat`.
typedef struct SlangBigFloat SlangBigFloat;

/// @brief Number of free lists in a region: blocks of 16, 32, ..., 2048 bytes.
#define SLANG_REGION_FREE_LISTS 8

/// @brief Type-stable generational descriptor header of a `Region`.
typedef struct SlangRegionHeader {
  uint64_t gen_flags; ///< Packed `[gen:56 | flags:8]` generation and status word.
  void* slab_head;    ///< Intrusive linked list of backing slabs in use.
  void* spare_slabs;  ///< Slabs kept by slang_rt_region_reset() for reuse.
  void* active_slab;  ///< Current bump-allocation slab.
  size_t bump_used;   ///< Bytes consumed in `active_slab`.
  size_t bump_cap;    ///< Total capacity of `active_slab`.
  void* free_lists[SLANG_REGION_FREE_LISTS]; ///< Freed blocks by size class.
  void* dtors; ///< Destructors of values given to slang_rt_region_defer_drop(), newest first.
} SlangRegionHeader;

/// @brief Opaque runtime handle to a `Region` arena.
typedef SlangRegionHeader SlangRegion;

/// @brief Memory of the struct `std.core.String`.
typedef struct SlangString {
  char* data;          ///< UTF-8 bytes; may be null when there are none.
  size_t length;       ///< Number of bytes.
  size_t cap;          ///< Number of bytes that fit.
  SlangRegion* region; ///< Region the bytes come from, or null for the heap.
  uint64_t gen;        ///< Generation of @ref region when it was made.
} SlangString;

/// @brief How a value is shown: the part of `f"{value:...}"` after the colon.
typedef struct SlangFmtSpec {
  uint32_t fill;     ///< Character that fills the width.
  uint32_t width;    ///< Characters to take at least.
  int32_t precision; ///< Digits after the point, or -1 when it has none.
  char align;        ///< `<`, `>`, or `^`; 0 for the default of the type.
  char sign;         ///< `+` or a space goes before numbers from zero up.
  char kind;         ///< Letter at the end, or 0.
  uint8_t alternate; ///< Not 0 for a prefix such as `0x`.
  uint8_t zero_pad;  ///< Not 0 to fill with zeros after the sign.
} SlangFmtSpec;

/// @brief Opaque runtime handle to a concurrent coroutine `Task![T]`.
typedef struct SlangTask SlangTask;

/// @brief Opaque runtime handle to a typed MPMC channel `Chan![T]`.
typedef struct SlangChan SlangChan;

/// @brief Runtime type descriptor emitted for boxed `Any` values.
typedef struct SlangTypeDesc {
  uint64_t type_id;  ///< FNV-1a 64-bit hash of the canonical type name.
  const char* name;  ///< NUL-terminated canonical type name.
  uint64_t size;     ///< Size in bytes of the concrete type.
  uint64_t align;    ///< Alignment in bytes of the concrete type.
  uint64_t is_boxed; ///< `1` when values live in a slang_rt_shared_new() box.
  /// Appends the value at `value` to `buf`, as written in a program when `repr` is not 0.
  void (*format)(const void* value, SlangString* buf, int32_t repr);
} SlangTypeDesc;

/// @brief Dynamically typed `Any` value (`{ *SlangTypeDesc, *void }` in LLVM IR).
typedef struct SlangAny {
  const SlangTypeDesc* desc; ///< Runtime type descriptor.
  void* data; ///< Plain data up to the size of a pointer inline, anything else in a shared box.
} SlangAny;

/// @brief Function pointer signature for test-interceptable runtime trap callbacks.
typedef void (*SlangTrapCallback)(const char* code, const char* message);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_TYPES_H
