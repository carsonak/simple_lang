/// @file
/// @brief Stable `extern "C"` runtime ABI (`slang_rt`) shared by AOT binaries and LLVM ORC LLJIT.

#ifndef SLANG_RUNTIME_RUNTIME_ABI_H
#define SLANG_RUNTIME_RUNTIME_ABI_H

#include <stddef.h>
#include <stdint.h>

#include "slang/support/compiler.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief UTF-8 string slice representation (`{ ptr, i64 }` in LLVM IR).
typedef struct SlangStr {
    const char* ptr; ///< Pointer to UTF-8 byte buffer (may be non-NUL-terminated).
    int64_t len;     ///< Byte length of the slice.
} SlangStr;

/// @brief Opaque runtime handle to an arbitrary-precision `bigint`.
typedef struct SlangBigInt SlangBigInt;

/// @brief Opaque runtime handle to an exact arbitrary-precision `bigrat`.
typedef struct SlangBigRat SlangBigRat;

/// @brief Opaque runtime handle to a configurable-precision `bigfloat`.
typedef struct SlangBigFloat SlangBigFloat;

/// @brief Opaque runtime handle to a format-string builder (`f"..."`).
typedef struct SlangFmtBuf SlangFmtBuf;

/// @brief Opaque runtime handle to an owned `String`.
typedef struct SlangString SlangString;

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

/// @brief Opaque runtime handle to a concurrent coroutine `Task![T]`.
typedef struct SlangTask SlangTask;

/// @brief Opaque runtime handle to a typed MPMC channel `Chan![T]`.
typedef struct SlangChan SlangChan;

/// @brief Runtime type descriptor emitted for boxed `Any` values.
typedef struct SlangTypeDesc {
    uint64_t type_id; ///< FNV-1a 64-bit hash of the canonical type name.
    const char* name; ///< NUL-terminated canonical type name.
    size_t size;      ///< Size in bytes of the concrete type.
    size_t align;     ///< Alignment in bytes of the concrete type.
    uint64_t is_boxed; ///< `1` when values live in a slang_rt_shared_new() box.
} SlangTypeDesc;

/// @brief Dynamically typed `Any` value (`{ *SlangTypeDesc, *void }` in LLVM IR).
typedef struct SlangAny {
    const SlangTypeDesc* desc; ///< Runtime type descriptor.
    void* data;                ///< Plain data up to 8 bytes inline, anything else in a shared box.
} SlangAny;

/// @brief Function pointer signature for test-interceptable runtime trap callbacks.
typedef void (*SlangTrapCallback)(const char* code, const char* message);

// ============================================================================
// Panic / Trap Handling
// ============================================================================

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

// ============================================================================
// Strings, I/O & Format-String Builder (`f"..."`)
// ============================================================================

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

/// @brief Finalizes @p buf into an owned String and frees @p buf.
/// @param buf Formatting buffer, consumed.
/// @param region Region the String's memory comes from, or `NULL` for the heap.
/// @return New String, released with slang_rt_string_drop().
SlangString* slang_rt_fmt_finish_string(SlangFmtBuf* buf, SlangRegion* region);

// ============================================================================
// Shared Boxes (closure environments and `Any` payloads)
// ============================================================================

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

/// @brief Returns the CLI argument at @p index as a SlangStr slice.
/// @param index Zero-based argument index.
/// @return UTF-8 SlangStr (empty if out of range).
SlangStr slang_rt_arg_at(int64_t index);

// ============================================================================
// Runtime Arbitrary-Precision `bigint` Hooks
// ============================================================================

/// @brief Creates a heap-owned SlangBigInt from a signed 64-bit integer.
/// @param value Initial signed integer.
/// @return Newly allocated SlangBigInt handle.
SlangBigInt* slang_rt_bigint_from_i64(int64_t value);

/// @brief Parses a decimal or prefixed (`0b`, `0o`, `0x`, `0z`) integer string into a SlangBigInt.
/// @param text NUL-terminated literal text.
/// @return Newly allocated SlangBigInt handle (panics on invalid format).
SlangBigInt* slang_rt_bigint_from_str(const char* text);

/// @brief Parses a decimal integer that does not end in NUL, such as `-123`.
/// @param text Digits with an optional minus sign.
/// @param len Byte length of @p text.
/// @return Newly allocated SlangBigInt handle (panics on invalid format).
SlangBigInt* slang_rt_bigint_from_decimal(const char* text, int64_t len)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Writes @p value in decimal.
/// @param value Number to format.
/// @param buf Output buffer, filled only when it is large enough.
/// @param cap Capacity of @p buf in bytes.
/// @return Length of the decimal form in bytes.
int64_t slang_rt_bigint_to_decimal(const SlangBigInt* value, uint8_t* buf,
                                   int64_t cap)
    SLANG_ACCESS(write_only, 2, 3);

/// @brief Parses a JSON number with correct rounding.
/// @param text Number in JSON syntax.
/// @param len Byte length of @p text.
/// @param out Receives the result; values too small to represent become zero
///        or a subnormal number.
/// @return `1` on success, `0` when the magnitude is too large.
int32_t slang_rt_parse_f64(const char* text, int64_t len, double* out)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Writes the shortest decimal form that reads back as @p value, always
///        with a fraction or an exponent.
/// @param value Finite number.
/// @param buf Output buffer of at least 32 bytes.
/// @return Number of bytes written.
int64_t slang_rt_format_f64(double value, uint8_t* buf);

/// @brief Checks that @p len bytes at @p ptr are well-formed UTF-8.
/// @param ptr Bytes to check.
/// @param len Byte count.
/// @return `1` when well-formed, `0` otherwise.
int32_t slang_rt_utf8_valid(const uint8_t* ptr, int64_t len)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Clones an existing SlangBigInt handle.
/// @param src Source handle.
/// @return Newly allocated copy.
SlangBigInt* slang_rt_bigint_clone(const SlangBigInt* src);

/// @brief Destroys and frees a SlangBigInt handle (`NULL`-safe).
/// @param val Handle to drop.
void slang_rt_bigint_drop(SlangBigInt* val);

/// @brief Computes `a + b` returning a new SlangBigInt handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Sum handle.
SlangBigInt* slang_rt_bigint_add(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Computes `a - b` returning a new SlangBigInt handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Difference handle.
SlangBigInt* slang_rt_bigint_sub(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Computes `a * b` returning a new SlangBigInt handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Product handle.
SlangBigInt* slang_rt_bigint_mul(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Computes truncated `a / b` (traps on division by zero).
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Quotient handle.
SlangBigInt* slang_rt_bigint_div(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Computes truncated `a % b` (traps on division by zero).
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Remainder handle.
SlangBigInt* slang_rt_bigint_mod(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Computes `base ** exp` (traps on negative exponent).
/// @param base Base operand.
/// @param exp Non-negative 64-bit exponent.
/// @return Power result handle.
SlangBigInt* slang_rt_bigint_pow(const SlangBigInt* base, int64_t exp);

/// @brief Computes `a & b` on the two's-complement values.
/// @param a Left operand.
/// @param b Right operand.
/// @return Result handle.
SlangBigInt* slang_rt_bigint_and(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Computes `a | b` on the two's-complement values.
/// @param a Left operand.
/// @param b Right operand.
/// @return Result handle.
SlangBigInt* slang_rt_bigint_or(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Computes `a ^ b` on the two's-complement values.
/// @param a Left operand.
/// @param b Right operand.
/// @return Result handle.
SlangBigInt* slang_rt_bigint_xor(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Computes `a << amount`; panics with `RT0005` when @p amount is
///        negative or too large to hold.
/// @param a Operand.
/// @param amount Number of bits.
/// @return Result handle.
SlangBigInt* slang_rt_bigint_shl(const SlangBigInt* a,
                                 const SlangBigInt* amount);

/// @brief Computes `a >> amount`, rounding down; panics with `RT0005` when
///        @p amount is negative.
/// @param a Operand.
/// @param amount Number of bits.
/// @return Result handle.
SlangBigInt* slang_rt_bigint_shr(const SlangBigInt* a,
                                 const SlangBigInt* amount);

/// @brief Computes `~a`.
/// @param a Operand.
/// @return Result handle.
SlangBigInt* slang_rt_bigint_not(const SlangBigInt* a);

/// @brief Computes unary `-a`.
/// @param a Operand.
/// @return Negated handle.
SlangBigInt* slang_rt_bigint_neg(const SlangBigInt* a);

/// @brief Three-way compares `a` and `b`.
/// @param a Left operand.
/// @param b Right operand.
/// @return `-1` if `a < b`, `0` if `a == b`, `+1` if `a > b`.
int32_t slang_rt_bigint_cmp(const SlangBigInt* a, const SlangBigInt* b);

/// @brief Converts a SlangBigInt to signed 64-bit integer (truncating if out of range).
/// @param a Operand.
/// @return Signed 64-bit value.
int64_t slang_rt_bigint_to_i64(const SlangBigInt* a);

/// @brief Creates a SlangBigInt from a fixed-width integer of any size.
/// @param words Two's complement value, lowest word first, sign- or
///        zero-extended to whole words.
/// @param count Number of words.
/// @param is_signed `1` when the highest bit is a sign.
/// @return Newly allocated SlangBigInt handle.
SlangBigInt* slang_rt_bigint_from_words(const uint64_t* words, int64_t count,
                                        int32_t is_signed);

/// @brief Writes @p a as a fixed-width integer, dropping bits that do not fit.
/// @param a Operand.
/// @param words Receives the two's complement value, lowest word first.
/// @param count Number of words.
void slang_rt_bigint_to_words(const SlangBigInt* a, uint64_t* words,
                              int64_t count);

/// @brief Creates a SlangBigInt from a float, dropping the fraction.
/// @param value Number (panics with `RT0006` on NaN and infinity).
/// @return Newly allocated SlangBigInt handle.
SlangBigInt* slang_rt_bigint_from_f64(double value);

/// @brief Converts a SlangBigInt to the closest `f64`.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
double slang_rt_bigint_to_f64(const SlangBigInt* a);

/// @brief Computes integer exponentiation `base ** exp` for 64-bit signed integers.
/// @param base Signed 64-bit base.
/// @param exp Non-negative exponent (traps if negative).
/// @return `base ** exp`.
int64_t slang_rt_i64_pow(int64_t base, int64_t exp);

// ============================================================================
// Runtime Arbitrary-Precision `bigrat` & `bigfloat` Hooks
// ============================================================================

/// @brief Creates a reduced SlangBigRat `num / den`.
/// @param num Signed 64-bit numerator.
/// @param den Non-zero signed 64-bit denominator.
/// @return Newly allocated SlangBigRat handle.
SlangBigRat* slang_rt_bigrat_from_i64(int64_t num, int64_t den);

/// @brief Creates the whole number @p value as a SlangBigRat.
/// @param value Non-null SlangBigInt handle.
/// @return Newly allocated SlangBigRat handle.
SlangBigRat* slang_rt_bigrat_from_bigint(const SlangBigInt* value);

/// @brief Converts a SlangBigRat to the closest `f64`.
/// @param a Operand.
/// @return Converted value.
double slang_rt_bigrat_to_f64(const SlangBigRat* a);

/// @brief Converts a SlangBigFloat to the closest `f64`.
/// @param a Operand.
/// @return Converted value.
double slang_rt_bigfloat_to_f64(const SlangBigFloat* a);

/// @brief Clones an existing SlangBigRat handle.
/// @param src Source handle (`NULL` clones as zero).
/// @return Newly allocated copy.
SlangBigRat* slang_rt_bigrat_clone(const SlangBigRat* src);

/// @brief Destroys and frees a SlangBigRat handle (`NULL`-safe).
/// @param val Handle to drop.
void slang_rt_bigrat_drop(SlangBigRat* val);

/// @brief Computes `a + b` returning a new SlangBigRat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Sum handle.
SlangBigRat* slang_rt_bigrat_add(const SlangBigRat* a, const SlangBigRat* b);

/// @brief Computes `a - b` returning a new SlangBigRat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Difference handle.
SlangBigRat* slang_rt_bigrat_sub(const SlangBigRat* a, const SlangBigRat* b);

/// @brief Computes `a * b` returning a new SlangBigRat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Product handle.
SlangBigRat* slang_rt_bigrat_mul(const SlangBigRat* a, const SlangBigRat* b);

/// @brief Computes `a / b` returning a new SlangBigRat handle (traps on zero divisor).
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Quotient handle.
SlangBigRat* slang_rt_bigrat_div(const SlangBigRat* a, const SlangBigRat* b);

/// @brief Computes unary `-a` for SlangBigRat.
/// @param a Operand.
/// @return Negated handle.
SlangBigRat* slang_rt_bigrat_neg(const SlangBigRat* a);

/// @brief Three-way compares two SlangBigRat handles (`-1`, `0`, `+1`).
/// @param a Left operand.
/// @param b Right operand.
/// @return Comparison sign.
int32_t slang_rt_bigrat_cmp(const SlangBigRat* a, const SlangBigRat* b);

/// @brief Creates a SlangBigFloat from a signed 64-bit integer with @p prec_bits precision.
/// @param value Integer value.
/// @param prec_bits Significand precision in bits (`<= 0` uses default).
/// @return Newly allocated SlangBigFloat handle.
SlangBigFloat* slang_rt_bigfloat_from_i64(int64_t value, int64_t prec_bits);

/// @brief Creates a SlangBigFloat from an IEEE-754 double with @p prec_bits precision.
/// @param value Double value.
/// @param prec_bits Significand precision in bits (`<= 0` uses default).
/// @return Newly allocated SlangBigFloat handle.
SlangBigFloat* slang_rt_bigfloat_from_f64(double value, int64_t prec_bits);

/// @brief Creates a SlangBigFloat from a SlangBigInt with @p prec_bits precision.
/// @param value Non-null SlangBigInt handle.
/// @param prec_bits Significand precision in bits (`<= 0` uses default).
/// @return Newly allocated SlangBigFloat handle.
SlangBigFloat* slang_rt_bigfloat_from_bigint(const SlangBigInt* value,
                                             int64_t prec_bits);

/// @brief Clones an existing SlangBigFloat handle.
/// @param src Source handle (`NULL` clones as zero).
/// @return Newly allocated copy.
SlangBigFloat* slang_rt_bigfloat_clone(const SlangBigFloat* src);

/// @brief Destroys and frees a SlangBigFloat handle (`NULL`-safe).
/// @param val Handle to drop.
void slang_rt_bigfloat_drop(SlangBigFloat* val);

/// @brief Computes `a + b` returning a new SlangBigFloat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Sum handle.
SlangBigFloat* slang_rt_bigfloat_add(const SlangBigFloat* a,
                                     const SlangBigFloat* b);

/// @brief Computes `a - b` returning a new SlangBigFloat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Difference handle.
SlangBigFloat* slang_rt_bigfloat_sub(const SlangBigFloat* a,
                                     const SlangBigFloat* b);

/// @brief Computes `a * b` returning a new SlangBigFloat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Product handle.
SlangBigFloat* slang_rt_bigfloat_mul(const SlangBigFloat* a,
                                     const SlangBigFloat* b);

/// @brief Computes `a / b` returning a new SlangBigFloat handle.
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Quotient handle.
SlangBigFloat* slang_rt_bigfloat_div(const SlangBigFloat* a,
                                     const SlangBigFloat* b);

/// @brief Computes unary `-a` for SlangBigFloat.
/// @param a Operand.
/// @return Negated handle.
SlangBigFloat* slang_rt_bigfloat_neg(const SlangBigFloat* a);

/// @brief Computes `sqrt(a)` for SlangBigFloat (traps if negative).
/// @param a Non-negative operand.
/// @return Square root handle.
SlangBigFloat* slang_rt_bigfloat_sqrt(const SlangBigFloat* a);

/// @brief Three-way compares two SlangBigFloat handles (`-1`, `0`, `+1`).
/// @param a Left operand.
/// @param b Right operand.
/// @return Comparison sign.
int32_t slang_rt_bigfloat_cmp(const SlangBigFloat* a, const SlangBigFloat* b);

// ============================================================================
// Region Slab Arenas & 56-Bit Generational Descriptors
// ============================================================================

/// @brief Creates a new exclusive Region arena with default initial slab capacity.
/// @return Pointer to type-stable SlangRegion descriptor.
SlangRegion* slang_rt_region_new(void);

/// @brief Creates a new exclusive Region arena pre-sized to at least @p capacity bytes.
/// @param capacity Requested initial byte capacity.
/// @return Pointer to type-stable SlangRegion descriptor.
SlangRegion* slang_rt_region_with_capacity(size_t capacity);

/// @brief Bump-allocates @p size bytes aligned to @p align inside @p region.
/// @param region Active arena handle.
/// @param size Byte count.
/// @param align Power-of-two alignment.
/// @return Zeroed payload pointer inside @p region's slabs.
void* slang_rt_region_alloc(SlangRegion* region, size_t size, size_t align)
    SLANG_ALLOC_SIZE(2);

/// @brief Extracts the current 56-bit generation tag from @p region.
/// @param region Active arena handle.
/// @return Packed generation word matching `SlangRegionHeader::gen_flags >> 8`.
uint64_t slang_rt_region_gen(const SlangRegion* region);

/// @brief Verifies that @p region's current generation matches @p expected_gen; traps on mismatch.
/// @param region Type-stable descriptor pointer.
/// @param expected_gen Expected 56-bit generation stored in a fat pointer.
void slang_rt_check_gen(const SlangRegion* region, uint64_t expected_gen);

/// @brief Drops an exclusive Region: bumps generation (invalidating stale fat pointers) and returns slabs to thread-local LIFO pool.
/// @param region Arena handle to drop (`NULL`-safe).
void slang_rt_region_drop(SlangRegion* region);

/// @brief Returns a block to @p region for reuse by the next allocation of its
///        size class. Blocks over 2048 bytes are kept until the region ends.
/// @param region Region the block came from.
/// @param ptr Block from slang_rt_region_alloc(), or null.
/// @param size Size it was allocated with.
void slang_rt_region_free(SlangRegion* region, void* ptr, size_t size);

/// @brief Empties @p region for reuse: its memory stays with it, and the
///        generation changes so that anything left from before traps.
/// @param region Region to empty.
void slang_rt_region_reset(SlangRegion* region);

/// @brief Destructor of one value kept in a region.
typedef void (*SlangRegionDtor)(void* value);

/// @brief Has @p dtor destroy @p value when @p region is reset or dropped.
///
/// Destructors run newest first, before the region's memory is reused.
/// @param region Region holding the value.
/// @param value Value in that region.
/// @param dtor Its destructor.
void slang_rt_region_defer_drop(SlangRegion* region, void* value,
                                SlangRegionDtor dtor);

// ============================================================================
// M:N Work-Stealing Coroutine Scheduler, Tasks & Channels
// ============================================================================

/// @brief Function signature executed by a spawned `Task` entry thunk.
typedef int64_t (*SlangTaskEntry)(void* env);

/// @brief Spawns a concurrent task onto the M:N work-stealing scheduler.
/// @param entry Task entry thunk returning a 64-bit result payload.
/// @param env Optional heap/arena environment passed to @p entry.
/// @return Owning SlangTask handle (`Task![T]`).
SlangTask* slang_rt_task_spawn(SlangTaskEntry entry, void* env);

/// @brief Blocks/awaits completion of @p task and returns its 64-bit result payload.
/// @param task Active task handle.
/// @return Task return value.
int64_t slang_rt_task_wait(SlangTask* task);

/// @brief Destroys one 64-bit payload word that owns memory or resources.
typedef void (*SlangWordDtor)(int64_t word);

/// @brief Registers how to destroy @p task's environment if it is cancelled before running.
/// @param task Active task handle owned by the caller.
/// @param dtor Destructor receiving the `env` passed to slang_rt_task_spawn().
/// @note An entry thunk that does run owns its environment and frees it itself.
void slang_rt_task_set_env_dtor(SlangTask* task, void (*dtor)(void* env));

/// @brief Registers how to destroy a task result that is never claimed.
/// @param task Active task handle owned by the caller.
/// @param dtor Destructor for the result word.
void slang_rt_task_set_result_dtor(SlangTask* task, SlangWordDtor dtor);

/// @brief Awaits @p task and transfers ownership of its result word to the caller.
/// @param task Active task handle.
/// @return Result word, or `0` when the task was cancelled before running.
/// @note Panics with `RT0008` if the result was already taken.
int64_t slang_rt_task_take(SlangTask* task);

/// @brief Polls whether @p task has completed without blocking.
/// @param task Active task handle.
/// @return `1` if completed, `0` otherwise.
int32_t slang_rt_task_is_done(const SlangTask* task);

/// @brief Requests cooperative cancellation of @p task.
/// @param task Active task handle.
void slang_rt_task_cancel(SlangTask* task);

/// @brief Detaches @p task so dropping the handle does not cancel or block on it.
/// @param task Active task handle.
void slang_rt_task_detach(SlangTask* task);

/// @brief Drops a `Task![T]` handle (implements cancel-on-drop if un-waited and un-detached).
/// @param task Task handle (`NULL`-safe).
void slang_rt_task_drop(SlangTask* task);

/// @brief Blocks until no task is queued or running, detached ones included.
/// @note The JIT calls this before it frees the code those tasks run.
void slang_rt_tasks_finish(void);

/// @brief Creates a new bounded/unbounded typed MPMC channel carrying 64-bit words/pointers.
/// @param capacity Ring capacity (`0` = unbounded queue).
/// @return Owning SlangChan handle.
SlangChan* slang_rt_chan_new(size_t capacity);

/// @brief Registers how to destroy values still queued when @p ch is dropped.
/// @param ch Channel handle.
/// @param dtor Destructor for each queued word.
void slang_rt_chan_set_elem_dtor(SlangChan* ch, SlangWordDtor dtor);

/// @brief Sends @p value into @p ch, blocking if bounded and full.
/// @param ch Active channel handle.
/// @param value 64-bit payload or pointer.
void slang_rt_chan_send(SlangChan* ch, int64_t value);

/// @brief Receives the next value from @p ch; sets `*ok = 1` on value or `*ok = 0` when closed and empty.
/// @param ch Active channel handle.
/// @param ok Optional status output pointer.
/// @return Received 64-bit payload (`0` if closed).
int64_t slang_rt_chan_recv(SlangChan* ch, int32_t* ok);

/// @brief Non-blocking receive from @p ch for `select` polling.
/// @param ch Channel handle.
/// @param out_val Output pointer receiving 64-bit payload (`0` if closed).
/// @param out_ok Output status pointer (`1` = received, `0` = closed & empty).
/// @return `1` if ready (received or closed), `0` if open and empty.
int32_t slang_rt_chan_try_recv(SlangChan* ch, int64_t* out_val, int32_t* out_ok);

/// @brief Non-blocking send into @p ch for `select` polling.
/// @param ch Channel handle.
/// @param value 64-bit payload or pointer.
/// @return `1` if sent, `0` if bounded and full.
int32_t slang_rt_chan_try_send(SlangChan* ch, int64_t value);

/// @brief Yields the current coroutine / worker thread during `select` polling.
void slang_rt_coro_yield(void);

/// @brief Closes @p ch so receivers observe end-of-stream after draining queued items.
/// @param ch Channel handle.
void slang_rt_chan_close(SlangChan* ch);

/// @brief Adds an owner to a shared channel handle (`NULL`-safe).
/// @param ch Channel handle; each retain needs a matching slang_rt_chan_drop().
void slang_rt_chan_retain(SlangChan* ch);

/// @brief Releases one owner of @p ch and frees it with the last one (`NULL`-safe).
/// @param ch Channel handle.
void slang_rt_chan_drop(SlangChan* ch);

// ============================================================================
// Runtime Telemetry (`--profile`) & Function Tracing (`--instrument-functions`)
// ============================================================================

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

// ============================================================================
// Thin OS Syscall & Raw Memory Shims (`rt_os.cpp`)
// ============================================================================

/// @brief Opens or creates a file descriptor with POSIX flags and mode.
/// @param path UTF-8 path bytes (need not be NUL-terminated).
/// @param path_len Byte length of @p path.
/// @param flags Bitflags (`1` = Read, `2` = Write, `4` = Create, `8` = Truncate, `16` = Append, `32` = Exclusive).
/// @param mode POSIX permission bits used when creating.
/// @return Non-negative file descriptor on success, or `-errno` on failure.
int32_t slang_rt_os_open(const char* path, int64_t path_len, int32_t flags,
                         uint32_t mode);

/// @brief Closes an open file descriptor.
/// @param fd File descriptor.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_close(int32_t fd);

/// @brief Reads up to @p len bytes from @p fd into @p buf.
/// @param fd File descriptor.
/// @param buf Destination buffer.
/// @param len Maximum bytes to read.
/// @return Non-negative byte count on success (`0` = EOF), or `-errno` on failure.
int64_t slang_rt_os_read(int32_t fd, uint8_t* buf, int64_t len)
    SLANG_ACCESS(write_only, 2, 3);

/// @brief Writes up to @p len bytes from @p buf to @p fd.
/// @param fd File descriptor.
/// @param buf Source buffer.
/// @param len Byte count to write.
/// @return Non-negative byte count written on success, or `-errno` on failure.
int64_t slang_rt_os_write(int32_t fd, const uint8_t* buf, int64_t len)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Positional read at @p offset without changing the file offset.
/// @param fd File descriptor.
/// @param buf Destination buffer.
/// @param len Maximum bytes to read.
/// @param offset Byte offset in file.
/// @return Non-negative byte count on success, or `-errno` on failure.
int64_t slang_rt_os_pread(int32_t fd, uint8_t* buf, int64_t len,
                          int64_t offset)
    SLANG_ACCESS(write_only, 2, 3);

/// @brief Positional write at @p offset without changing the file offset.
/// @param fd File descriptor.
/// @param buf Source buffer.
/// @param len Byte count to write.
/// @param offset Byte offset in file.
/// @return Non-negative byte count written on success, or `-errno` on failure.
int64_t slang_rt_os_pwrite(int32_t fd, const uint8_t* buf, int64_t len,
                           int64_t offset)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Repositions the file offset of @p fd.
/// @param fd File descriptor.
/// @param offset Signed byte offset.
/// @param whence `0` = `SEEK_SET`, `1` = `SEEK_CUR`, `2` = `SEEK_END`.
/// @return Resulting offset on success, or `-errno` on failure.
int64_t slang_rt_os_lseek(int32_t fd, int64_t offset, int32_t whence);

/// @brief Truncates or extends the file referred to by @p fd to @p length bytes.
/// @param fd File descriptor.
/// @param length Target byte length.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_ftruncate(int32_t fd, int64_t length);

/// @brief Flushes the data and metadata of @p fd to the storage device.
/// @param fd File descriptor.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_fsync(int32_t fd);

/// @brief Atomically renames @p old_p to @p new_p.
/// @param old_p Source path bytes.
/// @param old_len Byte length of @p old_p.
/// @param new_p Destination path bytes.
/// @param new_len Byte length of @p new_p.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_rename(const char* old_p, int64_t old_len,
                           const char* new_p, int64_t new_len);

/// @brief Unlinks (deletes) a file at @p path.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_unlink(const char* path, int64_t path_len);

/// @brief Creates a directory at @p path with @p mode permissions.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @param mode POSIX permission bits.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_mkdir(const char* path, int64_t path_len, uint32_t mode);

/// @brief Removes an empty directory at @p path.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_rmdir(const char* path, int64_t path_len);

/// @brief Changes POSIX permission bits on @p path.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @param mode POSIX permission bits.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_chmod(const char* path, int64_t path_len, uint32_t mode);

/// @brief Changes POSIX permission bits on open file descriptor @p fd.
/// @param fd File descriptor.
/// @param mode POSIX permission bits.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_fchmod(int32_t fd, uint32_t mode);

/// @brief Queries file metadata for @p path.
/// @param path Path bytes.
/// @param path_len Byte length of @p path.
/// @param out_size Optional output for file size in bytes.
/// @param out_mode Optional output for POSIX mode bits.
/// @param out_kind Optional output (`1` directory, `2` regular file, `0` other).
/// @param out_mtime_ns Optional output for the modification time in nanoseconds
///        since the Unix epoch.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_stat(const char* path, int64_t path_len, int64_t* out_size,
                         uint32_t* out_mode, int32_t* out_kind,
                         int64_t* out_mtime_ns);

/// @brief Queries file metadata for open file descriptor @p fd.
/// @param fd File descriptor.
/// @param out_size Optional output for file size in bytes.
/// @param out_mode Optional output for POSIX mode bits.
/// @param out_kind Optional output (`1` directory, `2` regular file, `0` other).
/// @param out_mtime_ns Optional output for the modification time in nanoseconds
///        since the Unix epoch.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_fstat(int32_t fd, int64_t* out_size, uint32_t* out_mode,
                          int32_t* out_kind, int64_t* out_mtime_ns);

/// @brief Copies an environment variable value into caller-provided @p buf.
/// @param name Environment variable name bytes.
/// @param name_len Byte length of @p name.
/// @param buf Destination buffer.
/// @param cap Capacity of @p buf in bytes.
/// @return Value byte length on success, or `-1` if unset.
int64_t slang_rt_os_getenv_buf(const char* name, int64_t name_len, uint8_t* buf,
                               int64_t cap);

/// @brief Copies the current working directory into caller-provided @p buf.
/// @param buf Destination buffer.
/// @param cap Capacity of @p buf in bytes.
/// @return Byte length of path on success, or `-errno` on failure.
int64_t slang_rt_os_getcwd(uint8_t* buf, int64_t cap)
    SLANG_ACCESS(write_only, 1, 2);

/// @brief Fills @p buf with @p len cryptographically secure random bytes.
/// @param buf Destination buffer.
/// @param len Byte count.
/// @return Bytes written on success, or `-errno` on failure.
int64_t slang_rt_os_getrandom(uint8_t* buf, int64_t len)
    SLANG_ACCESS(write_only, 1, 2);

/// @brief Returns monotonic clock timestamp in nanoseconds.
/// @return Monotonic nanoseconds since an arbitrary epoch.
int64_t slang_rt_os_clock_ns(void);

/// @brief Allocates @p size bytes on the C heap (profile-tracked when `--profile=alloc`).
/// @param size Byte count (`>= 1`).
/// @return Newly allocated pointer, or `NULL` on OOM.
void* slang_rt_mem_alloc(int64_t size)
    SLANG_ALLOC_SIZE(1);

/// @brief Reallocates @p ptr to @p new_size bytes.
/// @param ptr Existing heap pointer (or `NULL`).
/// @param new_size Target byte size.
/// @return Reallocated pointer.
void* slang_rt_mem_realloc(void* ptr, int64_t new_size)
    SLANG_ALLOC_SIZE(2);

/// @brief Frees a pointer previously returned by slang_rt_mem_alloc() / slang_rt_mem_realloc().
/// @param ptr Heap pointer (`NULL`-safe).
void slang_rt_mem_free(void* ptr);

/// @brief Copies @p n non-overlapping bytes from @p src to @p dst.
/// @param dst Destination pointer.
/// @param src Source pointer.
/// @param n Byte count.
void slang_rt_mem_copy(void* dst, const void* src, int64_t n)
    SLANG_ACCESS(write_only, 1, 3) SLANG_ACCESS(read_only, 2, 3);

/// @brief Copies @p n potentially overlapping bytes from @p src to @p dst.
/// @param dst Destination pointer.
/// @param src Source pointer.
/// @param n Byte count.
void slang_rt_mem_move(void* dst, const void* src, int64_t n)
    SLANG_ACCESS(write_only, 1, 3) SLANG_ACCESS(read_only, 2, 3);

/// @brief Fills @p n bytes at @p dst with byte value @p val.
/// @param dst Destination pointer.
/// @param val Fill byte value.
/// @param n Byte count.
void slang_rt_mem_set(void* dst, int32_t val, int64_t n)
    SLANG_ACCESS(write_only, 1, 3);

/// @brief Compares @p n bytes at @p a and @p b lexicographically.
/// @param a First buffer.
/// @param b Second buffer.
/// @param n Byte count.
/// @return `< 0`, `0`, or `> 0`.
int32_t slang_rt_mem_cmp(const void* a, const void* b, int64_t n)
    SLANG_ACCESS(read_only, 1, 3) SLANG_ACCESS(read_only, 2, 3);

/// @brief Hashes @p len bytes at @p ptr with 64-bit FNV-1a.
/// @param ptr Bytes to hash.
/// @param len Byte count.
/// @return Hash value.
uint64_t slang_rt_hash_bytes(const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Orders two strings byte by byte; a prefix sorts before the longer string.
/// @param a Bytes of the first string.
/// @param a_len Byte length of @p a.
/// @param b Bytes of the second string.
/// @param b_len Byte length of @p b.
/// @return Negative, zero, or positive as @p a is less than, equal to, or
///         greater than @p b.
int32_t slang_rt_str_cmp(const char* a, int64_t a_len, const char* b,
                         int64_t b_len);

// ============================================================================
// Socket & Linux `epoll` Netpoller Shims (`rt_net_poll.cpp`)
// ============================================================================

/// @brief Creates a non-blocking, close-on-exec socket.
/// @param domain Address family (`1` = IPv4 `AF_INET`, `2` = IPv6 `AF_INET6`).
/// @param type Socket kind (`1` = `SOCK_STREAM`, `2` = `SOCK_DGRAM`).
/// @param proto Protocol (`0` for default).
/// @return Non-negative socket fd on success, or `-errno` on failure.
int32_t slang_rt_os_socket(int32_t domain, int32_t type, int32_t proto);

/// @brief Binds socket @p fd to an IPv4 address (network byte order) and host-order @p port.
/// @param fd Socket file descriptor.
/// @param ip_be IPv4 address in network byte order (`0` = `INADDR_ANY`).
/// @param port Port in host byte order (`0` = ephemeral).
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_bind_v4(int32_t fd, uint32_t ip_be, uint16_t port);

/// @brief Marks stream socket @p fd as passive listener with @p backlog.
/// @param fd Socket file descriptor.
/// @param backlog Listen backlog.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_listen(int32_t fd, int32_t backlog);

/// @brief Accepts a pending connection on @p fd (returned non-blocking + CLOEXEC).
/// @param fd Listening socket fd.
/// @param out_ip_be Optional output for peer IPv4 address in network byte order.
/// @param out_port Optional output for peer port in host byte order.
/// @return Accepted client fd on success, or `-errno` (e.g. `-EAGAIN`) on failure.
int32_t slang_rt_os_accept(int32_t fd, uint32_t* out_ip_be,
                           uint16_t* out_port);

/// @brief Initiates a non-blocking IPv4 connection on @p fd.
/// @param fd Socket file descriptor.
/// @param ip_be Target IPv4 address in network byte order.
/// @param port Target port in host byte order.
/// @return `0` on immediate connect, or `-errno` (e.g. `-EINPROGRESS`) on pending/failure.
int32_t slang_rt_os_connect_v4(int32_t fd, uint32_t ip_be, uint16_t port);

/// @brief Sends a UDP datagram to an IPv4 peer.
/// @param fd Socket file descriptor.
/// @param buf Payload bytes.
/// @param len Payload length.
/// @param ip_be Target IPv4 address in network byte order.
/// @param port Target port in host byte order.
/// @return Bytes sent on success, or `-errno` on failure.
int64_t slang_rt_os_sendto_v4(int32_t fd, const uint8_t* buf, int64_t len,
                              uint32_t ip_be, uint16_t port);

/// @brief Receives a UDP datagram and records the peer IPv4 endpoint.
/// @param fd Socket file descriptor.
/// @param buf Destination buffer.
/// @param len Buffer capacity.
/// @param out_ip_be Optional output for peer IPv4 address in network byte order.
/// @param out_port Optional output for peer port in host byte order.
/// @return Bytes received on success, or `-errno` on failure.
int64_t slang_rt_os_recvfrom_v4(int32_t fd, uint8_t* buf, int64_t len,
                                uint32_t* out_ip_be, uint16_t* out_port);

/// @brief Sets an integer socket option (`SO_REUSEADDR`, `TCP_NODELAY`, etc.).
/// @param fd Socket file descriptor.
/// @param level Protocol level (`1` = `SOL_SOCKET`, `6` = `IPPROTO_TCP`).
/// @param optname Option constant (`1` = `SO_REUSEADDR`, `2` = `TCP_NODELAY`).
/// @param val Integer option value.
/// @return `0` on success, or `-errno` on failure.
int32_t slang_rt_os_setsockopt_int(int32_t fd, int32_t level, int32_t optname,
                                   int32_t val);

/// @brief Queries the bound local IPv4 port (useful after binding port `0`).
/// @param fd Socket file descriptor.
/// @return Bound port in host byte order, or `-errno` on failure.
int32_t slang_rt_os_getsockname_port_v4(int32_t fd);

/// @brief Waits for I/O readiness on @p fd using Linux `epoll`.
/// @param fd File or socket descriptor.
/// @param events Requested mask (`1` = readable `EPOLLIN`, `2` = writable `EPOLLOUT`).
/// @param timeout_ms Timeout in milliseconds (`-1` = infinite, `0` = immediate poll).
/// @return Ready bitmask (`1` = readable, `2` = writable, `4` = err/hup), `0` on timeout, or `-errno`.
int32_t slang_rt_poll_wait(int32_t fd, int32_t events, int32_t timeout_ms);

// ============================================================================
// Coroutine-Aware Synchronization Primitives (`rt_sync.cpp`)
// ============================================================================

/// @brief Opaque runtime handle to a coroutine-aware mutex.
typedef struct SlangMutex SlangMutex;

/// @brief Opaque runtime handle to a counting semaphore.
typedef struct SlangSemaphore SlangSemaphore;

/// @brief Opaque runtime handle to a WaitGroup barrier.
typedef struct SlangWaitGroup SlangWaitGroup;

/// @brief Allocates a new unlocked SlangMutex.
/// @return Owning SlangMutex handle.
SlangMutex* slang_rt_mutex_new(void);

/// @brief Acquires @p m, yielding cleanly if contended.
/// @param m Mutex handle.
void slang_rt_mutex_lock(SlangMutex* m);

/// @brief Attempts to acquire @p m without blocking.
/// @param m Mutex handle.
/// @return `1` if acquired, `0` if already locked.
int32_t slang_rt_mutex_try_lock(SlangMutex* m);

/// @brief Releases @p m.
/// @param m Mutex handle.
void slang_rt_mutex_unlock(SlangMutex* m);

/// @brief Destroys and frees a SlangMutex (`NULL`-safe).
/// @param m Mutex handle.
void slang_rt_mutex_drop(SlangMutex* m);

/// @brief Allocates a counting semaphore initialized with @p permits.
/// @param permits Initial permit count (`>= 0`).
/// @return Owning SlangSemaphore handle.
SlangSemaphore* slang_rt_sem_new(int64_t permits);

/// @brief Decrements @p s, waiting cleanly if zero permits remain.
/// @param s Semaphore handle.
void slang_rt_sem_acquire(SlangSemaphore* s);

/// @brief Attempts to acquire one permit without blocking.
/// @param s Semaphore handle.
/// @return `1` if acquired, `0` otherwise.
int32_t slang_rt_sem_try_acquire(SlangSemaphore* s);

/// @brief Increments @p s by one permit and wakes a waiter.
/// @param s Semaphore handle.
void slang_rt_sem_release(SlangSemaphore* s);

/// @brief Destroys and frees a SlangSemaphore (`NULL`-safe).
/// @param s Semaphore handle.
void slang_rt_sem_drop(SlangSemaphore* s);

/// @brief Allocates a new SlangWaitGroup with counter `0`.
/// @return Owning SlangWaitGroup handle.
SlangWaitGroup* slang_rt_wg_new(void);

/// @brief Adds @p delta to the WaitGroup counter.
/// @param wg WaitGroup handle.
/// @param delta Signed counter adjustment.
void slang_rt_wg_add(SlangWaitGroup* wg, int64_t delta);

/// @brief Decrements the WaitGroup counter by `1` and wakes waiters when zero.
/// @param wg WaitGroup handle.
void slang_rt_wg_done(SlangWaitGroup* wg);

/// @brief Blocks until the WaitGroup counter reaches `0`.
/// @param wg WaitGroup handle.
void slang_rt_wg_wait(SlangWaitGroup* wg);

/// @brief Destroys and frees a SlangWaitGroup (`NULL`-safe).
/// @param wg WaitGroup handle.
void slang_rt_wg_drop(SlangWaitGroup* wg);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RUNTIME_ABI_H
