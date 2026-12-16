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

/// @brief Creates a `String` holding a copy of @p len bytes.
/// @param ptr UTF-8 bytes; may be null when @p len is 0.
/// @param len Number of bytes.
/// @param region Region that owns the string, or null for the heap.
/// @return New string.
SlangString* slang_rt_string_new(const char* ptr, int64_t len,
                                 SlangRegion* region)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Appends UTF-8 bytes, which may be part of @p s itself.
/// @param s String to grow.
/// @param ptr Bytes to append.
/// @param len Number of bytes.
void slang_rt_string_push(SlangString* s, const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Appends one Unicode scalar value.
/// @param s String to grow.
/// @param codepoint Scalar value.
void slang_rt_string_push_char(SlangString* s, uint32_t codepoint);

/// @brief Empties the string and keeps its memory.
/// @param s String to clear.
void slang_rt_string_clear(SlangString* s);

/// @brief Lends the content as a `str`.
/// @param s String, or null.
/// @return Bytes valid until the string changes or is destroyed.
SlangStr slang_rt_string_view(const SlangString* s);

/// @brief Copies a String out of a region that is about to end.
/// @param s Handle, replaced when its String lives in @p from.
/// @param from Region being left.
/// @param to Region that receives the copy, or `NULL` for the heap.
void slang_rt_string_relocate(SlangString** s, SlangRegion* from,
                              SlangRegion* to);

/// @brief Destroys a string; one in a region is freed with the region.
/// @param s String, or null.
void slang_rt_string_drop(SlangString* s);

/// @brief Prints a UTF-8 SlangStr to stdout without trailing newline.
/// @param ptr Pointer to UTF-8 bytes.
/// @param len Byte length.
void slang_rt_print_str(const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Prints a UTF-8 SlangStr followed by `\n` to stdout.
/// @param ptr Pointer to UTF-8 bytes.
/// @param len Byte length.
void slang_rt_println_str(const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Prints a UTF-8 SlangStr to stderr without trailing newline.
/// @param ptr Pointer to UTF-8 bytes.
/// @param len Byte length.
void slang_rt_eprint_str(const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Prints a UTF-8 SlangStr followed by `\n` to stderr.
/// @param ptr Pointer to UTF-8 bytes.
/// @param len Byte length.
void slang_rt_eprintln_str(const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Prints a signed 64-bit integer followed by `\n` to stdout.
/// @param value Integer to print.
void slang_rt_println_i64(int64_t value);

/// @brief Records process CLI arguments for `std.env.args()`.
/// @param argc Argument count.
/// @param argv Null-terminated argument string array.
void slang_rt_set_args(int32_t argc, const char* const* argv);

/// @brief Returns the number of recorded CLI arguments.
/// @return Argument count (`>= 0`).
int64_t slang_rt_args_count(void);

/// @brief Returns which test the program is to run.
/// @return Number in the first argument, or -1 without one.
int64_t slang_rt_test_index(void);

/// @brief Returns the CLI argument at @p index as a SlangStr slice.
/// @param index Zero-based argument index.
/// @return UTF-8 SlangStr (empty if out of range).
SlangStr slang_rt_arg_at(int64_t index);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_SHARED_H
