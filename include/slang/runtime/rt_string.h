/// @file
/// @brief Strings, output, and the builder behind format strings.

#ifndef SLANG_RUNTIME_RT_STRING_H
#define SLANG_RUNTIME_RT_STRING_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Allocates a new empty format-string builder buffer.
/// @return Owning pointer to SlangFmtBuf (consumed by slang_rt_fmt_finish()).
SlangFmtBuf* slang_rt_fmt_begin(void);

/// @brief Appends a literal or dynamic UTF-8 string slice with optional format spec.
/// @param buf Active format builder.
/// @param ptr Pointer to UTF-8 bytes.
/// @param len Byte length.
/// @param spec NUL-terminated format specifier (empty `""` for default).
void slang_rt_fmt_str(SlangFmtBuf* buf, const char* ptr, int64_t len,
                      const char* spec)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Appends a signed 64-bit integer formatted according to @p spec (`d`, `x`, `X`, `b`, `o`, `z`).
/// @param buf Active format builder.
/// @param value Signed 64-bit integer value.
/// @param spec NUL-terminated format specifier.
void slang_rt_fmt_i64(SlangFmtBuf* buf, int64_t value, const char* spec);

/// @brief Appends an unsigned 64-bit integer formatted according to @p spec.
/// @param buf Active format builder.
/// @param value Unsigned 64-bit integer value.
/// @param spec NUL-terminated format specifier.
void slang_rt_fmt_u64(SlangFmtBuf* buf, uint64_t value, const char* spec);

/// @brief Appends an IEEE-754 double formatted according to @p spec (`f`, `e`, `E`, `.precision`).
/// @param buf Active format builder.
/// @param value Floating-point value.
/// @param spec NUL-terminated format specifier.
void slang_rt_fmt_f64(SlangFmtBuf* buf, double value, const char* spec);

/// @brief Appends a Unicode scalar `char` (`i32`) encoded as UTF-8.
/// @param buf Active format builder.
/// @param codepoint Unicode scalar value.
/// @param spec NUL-terminated format specifier.
void slang_rt_fmt_char(SlangFmtBuf* buf, uint32_t codepoint, const char* spec);

/// @brief Appends a boolean (`"true"` / `"false"`).
/// @param buf Active format builder.
/// @param value Non-zero for `true`, zero for `false`.
/// @param spec NUL-terminated format specifier.
void slang_rt_fmt_bool(SlangFmtBuf* buf, int32_t value, const char* spec);

/// @brief Appends what an `Any` holds.
/// @param buf Active format builder.
/// @param desc Type of the content; `NULL` for an empty `Any`.
/// @param data Content or its box, as in SlangAny.
/// @param repr Non-zero to write it as in a program.
void slang_rt_fmt_any(SlangFmtBuf* buf, const SlangTypeDesc* desc, void* data,
                      int32_t repr);

/// @brief Appends an arbitrary-precision `bigint` formatted according to @p spec (`d`, `x`, `X`, `b`, `o`, `z`).
/// @param buf Active format builder.
/// @param value Non-null SlangBigInt handle.
/// @param spec NUL-terminated format specifier.
void slang_rt_fmt_bigint(SlangFmtBuf* buf, const SlangBigInt* value,
                         const char* spec);

/// @brief Appends an exact `bigrat` formatted as `"p"` or `"p/q"`.
/// @param buf Active format builder.
/// @param value Non-null SlangBigRat handle.
/// @param spec NUL-terminated format specifier.
void slang_rt_fmt_bigrat(SlangFmtBuf* buf, const SlangBigRat* value,
                         const char* spec);

/// @brief Appends a `bigfloat` formatted as a decimal string.
/// @param buf Active format builder.
/// @param value Non-null SlangBigFloat handle.
/// @param spec NUL-terminated format specifier.
void slang_rt_fmt_bigfloat(SlangFmtBuf* buf, const SlangBigFloat* value,
                           const char* spec);

/// @brief Appends a valid `simple_lang` double-quoted escaped string literal to @p buf.
/// @param buf Active format builder.
/// @param ptr Pointer to UTF-8 bytes.
/// @param len Byte length.
void slang_rt_fmt_str_repr(SlangFmtBuf* buf, const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Appends a valid `simple_lang` single-quoted escaped char literal to @p buf.
/// @param buf Active format builder.
/// @param codepoint Unicode scalar value.
void slang_rt_fmt_char_repr(SlangFmtBuf* buf, uint32_t codepoint);

/// @brief Appends a hexadecimal pointer representation (`0x...`) to @p buf.
/// @param buf Active format builder.
/// @param ptr Pointer value (may be `NULL`).
void slang_rt_fmt_ptr(SlangFmtBuf* buf, const void* ptr);

/// @brief Writes @p buf directly to stdout or stderr, optionally appends `\n`, flushes, and frees @p buf.
/// @param buf Builder consumed by this call.
/// @param newline Non-zero to append `\n`.
/// @param to_stderr Non-zero to write to `stderr` instead of `stdout`.
void slang_rt_fmt_print(SlangFmtBuf* buf, int32_t newline, int32_t to_stderr);

/// @brief Stops the program with @p buf as the message, and frees @p buf.
/// @param buf Builder consumed by this call.
/// @param code Run-time error code, such as `"RT0014"`.
void slang_rt_fmt_panic(SlangFmtBuf* buf, const char* code);

/// @brief Finalizes @p buf into an owned String and frees @p buf.
/// @param buf Formatting buffer, consumed.
/// @param out Receives the String.
/// @param region Region the String's memory comes from, or `NULL` for the heap.
void slang_rt_fmt_finish_string(SlangFmtBuf* buf, SlangString* out,
                                SlangRegion* region);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_STRING_H
