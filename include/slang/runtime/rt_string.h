/// @file
/// @brief Growth of `String`, text of values, and output.
///
/// The functions that append take the `String` behind a format buffer: the struct `std.core.FmtBuf`
/// has no other field.

#ifndef SLANG_RUNTIME_RT_STRING_H
#define SLANG_RUNTIME_RT_STRING_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Moves the text of a String to a larger block.
/// @param out String to grow.
/// @param min_cap Bytes that must fit; more memory than that is taken, so that appending little by
///   little copies each byte only a few times.
void slang_rt_string_grow(SlangString* out, uint64_t min_cap);

/// @brief Fills up what was written last to the width of @p spec.
/// @param out Text.
/// @param start Length of the text before the value was written.
/// @param spec Width, alignment, and fill character.
void slang_rt_fmt_pad(SlangString* out, uint64_t start, const SlangFmtSpec* spec);

/// @brief Appends a signed integer.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it.
void slang_rt_fmt_i64(SlangString* out, int64_t value, const SlangFmtSpec* spec);

/// @brief Appends an unsigned integer.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it.
void slang_rt_fmt_u64(SlangString* out, uint64_t value, const SlangFmtSpec* spec);

/// @brief Appends a floating-point number.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null for the fewest digits that read back as the same number.
void slang_rt_fmt_f64(SlangString* out, double value, const SlangFmtSpec* spec);

/// @brief The same for an `f32`, which needs fewer digits.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null for the fewest digits that read back as the same number.
void slang_rt_fmt_f32(SlangString* out, float value, const SlangFmtSpec* spec);

/// @brief Appends a `bigint`.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null.
void slang_rt_fmt_bigint(SlangString* out, const SlangBigInt* value, const SlangFmtSpec* spec);

/// @brief Appends a `bigrat` as `p` or `p/q`.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null.
void slang_rt_fmt_bigrat(SlangString* out, const SlangBigRat* value, const SlangFmtSpec* spec);

/// @brief Appends a `bigfloat` as a decimal number.
/// @param out Receives the text.
/// @param value Number.
/// @param spec How to show it, or null.
void slang_rt_fmt_bigfloat(SlangString* out, const SlangBigFloat* value, const SlangFmtSpec* spec);

/// @brief Appends a text as a string literal.
/// @param out Receives the text.
/// @param ptr UTF-8 bytes.
/// @param len Number of bytes.
void slang_rt_fmt_str_repr(SlangString* out, const char* ptr, int64_t len)
    SLANG_ACCESS(read_only, 2, 3);

/// @brief Appends a character as a character literal.
/// @param out Receives the text.
/// @param codepoint Unicode scalar value.
void slang_rt_fmt_char_repr(SlangString* out, uint32_t codepoint);

/// @brief Appends an address, such as `0x7f00`.
/// @param out Receives the text.
/// @param ptr Address; may be null.
void slang_rt_fmt_ptr(SlangString* out, const void* ptr);

/// @brief Appends what an `Any` holds.
/// @param out Receives the text.
/// @param desc Type of the content; null for an empty `Any`.
/// @param data Content or its box, as in SlangAny.
/// @param repr Non-zero to write it as in a program.
void slang_rt_fmt_any(SlangString* out, const SlangTypeDesc* desc, void* data, int32_t repr);

/// @brief Stops the program.
/// @param text Message; its memory is released.
/// @param code Run-time error code, such as `"RT0014"`.
void slang_rt_fmt_panic(SlangString* text, const char* code);

/// @brief Makes an empty text for slang_rt_print_end(), with the memory that the last one left.
/// @param out Receives the text.
void slang_rt_print_begin(SlangString* out);

/// @brief Writes a text to stdout or stderr in one piece.
///
/// Stdout has a buffer, which is written when it is full, when the program ends or stops, and
/// before it reads stdin. On a terminal it is written at once.
/// @param text Text; left empty and without memory.
/// @param newline Non-zero to add a line break.
/// @param to_stderr Non-zero for stderr, which is never buffered.
void slang_rt_print_end(SlangString* text, int32_t newline, int32_t to_stderr);

/// @brief Writes what is in the buffer of stdout.
/// @return 0, or the negated `errno` of the failure.
int32_t slang_rt_stdout_flush(void);

/// @brief Writes what is in the buffer of stdout when `main` has ended but coroutines still run: a
///        signal may end the program before its last flush.
///
/// Does nothing while another thread prints. That one may be stuck, and must not keep the program
/// from ending. Stops with RT0018 when writing fails.
void slang_rt_stdout_flush_if_free(void);

/// @brief Writes what is in the buffer of stdout at the end of a program, which stops with RT0018
///        when that fails.
void slang_rt_stdout_finish(void);

/// @brief Writes the buffer of stdout in a signal handler that stops the program. Takes no lock,
///        since the program may have it.
void slang_rt_stdout_rescue(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_STRING_H
