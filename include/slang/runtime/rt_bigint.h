/// @file
/// @brief Arbitrary-precision numbers: `bigint`, `bigrat`, and `bigfloat`.

#ifndef SLANG_RUNTIME_RT_BIGINT_H
#define SLANG_RUNTIME_RT_BIGINT_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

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
int64_t slang_rt_bigint_to_decimal(const SlangBigInt* value, uint8_t* buf, int64_t cap)
    SLANG_ACCESS(write_only, 2, 3);

/// @brief Parses a decimal floating-point number that fills @p text, with correct rounding: JSON
///        numbers and `f64.from_str`.
/// @param text The number, with an optional sign; `inf` and `nan` too.
/// @param len Byte length of @p text.
/// @param out Receives the result; values too small to represent become zero or a subnormal number.
/// @return `1` on success, `0` when the magnitude is too large, `-1` when @p text is no number or
///         has more after it.
int32_t slang_rt_parse_f64(const char* text, int64_t len, double* out)
    SLANG_ACCESS(read_only, 1, 2);

/// @brief Like slang_rt_parse_f64(), for `f32.from_str`. Rounds once, from the text.
/// @param text The number, with an optional sign; `inf` and `nan` too.
/// @param len Byte length of @p text.
/// @param out Receives the result; values too small to represent become zero or a subnormal number.
/// @return As slang_rt_parse_f64().
int32_t slang_rt_parse_f32(const char* text, int64_t len, float* out) SLANG_ACCESS(read_only, 1, 2);

/// @brief Writes the shortest decimal form that reads back as @p value, always with a fraction or
///        an exponent.
/// @param value Finite number.
/// @param buf Output buffer of at least 32 bytes.
/// @return Number of bytes written.
int64_t slang_rt_format_f64(double value, uint8_t* buf);

/// @brief Finds how much of @p len bytes at @p ptr is well-formed UTF-8.
/// @param ptr Bytes to check.
/// @param len Byte count.
/// @return Number of bytes before the first that does not belong to a character; @p len when all
///         do.
int64_t slang_rt_utf8_prefix(const uint8_t* ptr, int64_t len) SLANG_ACCESS(read_only, 1, 2);

/// @brief Stops the program because a text is cut inside a character (`RT0020`).
/// @param ptr The whole text.
/// @param len Its byte count.
/// @param at Where it is cut; not at the start or end of a character.
/// @param place Where in the source, or an empty string.
void slang_rt_text_cut(const uint8_t* ptr, int64_t len, int64_t at, const char* place);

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

/// @brief Computes `base ** exp`.
/// @param base Any value.
/// @param exp Exponent. A negative one, or one that gives more than 2^30 bits,
///            stops the program (`RT0005`).
/// @return New value.
SlangBigInt* slang_rt_bigint_pow(const SlangBigInt* base, const SlangBigInt* exp);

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

/// @brief Computes `a << amount`; panics with `RT0005` when @p amount is negative or too large to
///        hold.
/// @param a Operand.
/// @param amount Number of bits.
/// @return Result handle.
SlangBigInt* slang_rt_bigint_shl(const SlangBigInt* a, const SlangBigInt* amount);

/// @brief Computes `a >> amount`, rounding down; panics with `RT0005` when @p amount is negative.
/// @param a Operand.
/// @param amount Number of bits.
/// @return Result handle.
SlangBigInt* slang_rt_bigint_shr(const SlangBigInt* a, const SlangBigInt* amount);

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
/// @param words Two's complement value, lowest word first, sign- or zero-extended to whole words.
/// @param count Number of words.
/// @param is_signed `1` when the highest bit is a sign.
/// @return Newly allocated SlangBigInt handle.
SlangBigInt* slang_rt_bigint_from_words(const uint64_t* words, int64_t count, int32_t is_signed);

/// @brief Writes @p a as a fixed-width integer, dropping bits that do not fit.
/// @param a Operand.
/// @param words Receives the two's complement value, lowest word first.
/// @param count Number of words.
void slang_rt_bigint_to_words(const SlangBigInt* a, uint64_t* words, int64_t count);

/// @brief Creates a SlangBigInt from a float, dropping the fraction.
/// @param value Number (panics with `RT0006` on NaN and infinity).
/// @return Newly allocated SlangBigInt handle.
SlangBigInt* slang_rt_bigint_from_f64(double value);

/// @brief Converts a SlangBigInt to the closest `f64`.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
double slang_rt_bigint_to_f64(const SlangBigInt* a);

/// @brief Converts a SlangBigInt to the closest `f32`, rounding once.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
float slang_rt_bigint_to_f32(const SlangBigInt* a);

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

/// @brief The numerator of @p a in lowest terms; its sign is the number's.
/// @param a The rational.
/// @return A new integer.
SlangBigInt* slang_rt_bigrat_num(const SlangBigRat* a);

/// @brief The denominator of @p a in lowest terms, always positive.
/// @param a The rational.
/// @return A new integer.
SlangBigInt* slang_rt_bigrat_den(const SlangBigRat* a);

/// @brief Bits needed to write the magnitude of @p a; 0 for zero.
/// @param a The integer.
/// @return The count.
uint64_t slang_rt_bigint_bit_len(const SlangBigInt* a);

/// @brief Converts a SlangBigRat to the closest `f64`.
/// @param a Operand.
/// @return Converted value.
double slang_rt_bigrat_to_f64(const SlangBigRat* a);

/// @brief Converts a SlangBigRat to the closest `f32`, rounding once.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
float slang_rt_bigrat_to_f32(const SlangBigRat* a);

/// @brief Converts a SlangBigFloat to the closest `f64`.
/// @param a Operand.
/// @return Converted value.
double slang_rt_bigfloat_to_f64(const SlangBigFloat* a);

/// @brief Converts a SlangBigFloat to the closest `f32`, rounding once.
/// @param a Operand.
/// @return Converted value, infinite when out of range.
float slang_rt_bigfloat_to_f32(const SlangBigFloat* a);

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

/// @brief Computes what is left of `a / b` when the quotient is cut to a whole number.
/// @param a Dividend, which gives the result its sign.
/// @param b Non-zero divisor.
/// @return Handle of the exact remainder.
SlangBigRat* slang_rt_bigrat_mod(const SlangBigRat* a, const SlangBigRat* b);

/// @brief Computes unary `-a` for SlangBigRat.
/// @param a Operand.
/// @return Negated handle.
SlangBigRat* slang_rt_bigrat_neg(const SlangBigRat* a);

/// @brief Three-way compares two SlangBigRat handles (`-1`, `0`, `+1`).
/// @param a Left operand.
/// @param b Right operand.
/// @return Comparison sign.
int32_t slang_rt_bigrat_cmp(const SlangBigRat* a, const SlangBigRat* b);

/// @brief Creates a SlangBigFloat from a signed 64-bit integer.
/// @param value Integer value.
/// @param digits Decimal digits of the precision (`<= 0` uses the default).
/// @return Newly allocated SlangBigFloat handle.
SlangBigFloat* slang_rt_bigfloat_from_i64(int64_t value, int64_t digits);

/// @brief Creates a SlangBigFloat from an IEEE-754 double.
/// @param value Double value.
/// @param digits Decimal digits of the precision (`<= 0` uses the default).
/// @return Newly allocated SlangBigFloat handle.
SlangBigFloat* slang_rt_bigfloat_from_f64(double value, int64_t digits);

/// @brief Creates a SlangBigFloat from a SlangBigInt.
/// @param value Non-null SlangBigInt handle.
/// @param digits Decimal digits of the precision (`<= 0` uses the default).
/// @return Newly allocated SlangBigFloat handle.
SlangBigFloat* slang_rt_bigfloat_from_bigint(const SlangBigInt* value, int64_t digits);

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
SlangBigFloat* slang_rt_bigfloat_add(const SlangBigFloat* a, const SlangBigFloat* b);

/// @brief Computes `a - b` returning a new SlangBigFloat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Difference handle.
SlangBigFloat* slang_rt_bigfloat_sub(const SlangBigFloat* a, const SlangBigFloat* b);

/// @brief Computes `a * b` returning a new SlangBigFloat handle.
/// @param a Left operand.
/// @param b Right operand.
/// @return Product handle.
SlangBigFloat* slang_rt_bigfloat_mul(const SlangBigFloat* a, const SlangBigFloat* b);

/// @brief Computes `a / b` returning a new SlangBigFloat handle.
/// @param a Dividend.
/// @param b Non-zero divisor.
/// @return Quotient handle.
SlangBigFloat* slang_rt_bigfloat_div(const SlangBigFloat* a, const SlangBigFloat* b);

/// @brief Computes what is left of `a / b` when the quotient is cut to a whole number.
/// @param a Dividend, which gives the result its sign.
/// @param b Non-zero divisor.
/// @return Handle of the exact remainder.
SlangBigFloat* slang_rt_bigfloat_mod(const SlangBigFloat* a, const SlangBigFloat* b);

/// @brief Computes unary `-a` for SlangBigFloat.
/// @param a Operand.
/// @return Negated handle.
SlangBigFloat* slang_rt_bigfloat_neg(const SlangBigFloat* a);

/// @brief Computes `sqrt(a)` for SlangBigFloat (traps if negative).
/// @param a Non-negative operand.
/// @return Square root handle.
SlangBigFloat* slang_rt_bigfloat_sqrt(const SlangBigFloat* a);

/// @brief Computes `e` raised to a SlangBigFloat (traps if the result is out of range).
/// @param a Exponent.
/// @return Result handle.
SlangBigFloat* slang_rt_bigfloat_exp(const SlangBigFloat* a);

/// @brief Computes the natural logarithm of a SlangBigFloat (traps if not positive).
/// @param a Positive operand.
/// @return Result handle.
SlangBigFloat* slang_rt_bigfloat_ln(const SlangBigFloat* a);

/// @brief Computes the logarithm to base 2 of a SlangBigFloat (traps if not positive).
/// @param a Positive operand.
/// @return Result handle.
SlangBigFloat* slang_rt_bigfloat_log2(const SlangBigFloat* a);

/// @brief Computes the logarithm to base 10 of a SlangBigFloat (traps if not positive).
/// @param a Positive operand.
/// @return Result handle.
SlangBigFloat* slang_rt_bigfloat_log10(const SlangBigFloat* a);

/// @brief Computes the logarithm of a SlangBigFloat to any base (traps if there is none).
/// @param a Positive operand.
/// @param base Positive base other than 1.
/// @return Result handle.
SlangBigFloat* slang_rt_bigfloat_log(const SlangBigFloat* a, const SlangBigFloat* base);

/// @brief Three-way compares two SlangBigFloat handles (`-1`, `0`, `+1`).
/// @param a Left operand.
/// @param b Right operand.
/// @return Comparison sign.
int32_t slang_rt_bigfloat_cmp(const SlangBigFloat* a, const SlangBigFloat* b);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_BIGINT_H
