/// @file
/// @brief Growth of `String`, and the text of values.

#include "rt_format.hpp"

#include "slang/runtime/rt_region.h"
#include "slang/runtime/rt_string.h"
#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_profile.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <system_error>

namespace {

using slang::runtime::append;

/// Smallest block that a String takes.
constexpr std::size_t kSmallest = 16;

/// @brief Makes room for more bytes at the end of a String.
/// @param out String to extend.
/// @param count Number of bytes.
/// @return Their place. They do not count as text yet.
char* tail(SlangString& out, std::size_t count)
{
    if (count > out.cap - out.length)
        slang_rt_string_grow(&out, out.length + count);
    return out.data + out.length;
}

/// @brief Appends one Unicode scalar value.
/// @param out Receives the text.
/// @param code Scalar value.
void append_char(SlangString& out, std::uint32_t code)
{
    if (code < 0x80U) {
        *tail(out, 1) = static_cast<char>(code);
        ++out.length;
        return;
    }
    // The first byte tells how many follow; those hold 6 bits each.
    const std::size_t follow = code < 0x800U ? 1 : (code < 0x10000U ? 2 : 3);
    char* at = tail(out, follow + 1);
    const std::uint32_t mark = (0xFF00U >> (follow + 1)) & 0xFFU;
    *at++ = static_cast<char>(mark | (code >> (6 * follow)));
    for (std::size_t i = follow; i > 0; --i)
        *at++ = static_cast<char>(0x80U | ((code >> (6 * (i - 1))) & 0x3FU));
    out.length += follow + 1;
}

/// @brief Appends a character as it is written in a literal.
/// @param out Receives the text.
/// @param code Scalar value.
/// @param quote Quote around the literal.
void append_escaped(SlangString& out, std::uint32_t code, char quote)
{
    switch (code) {
    case '\\': return append(out, "\\\\");
    case '\n': return append(out, "\\n");
    case '\r': return append(out, "\\r");
    case '\t': return append(out, "\\t");
    case '\0': return append(out, "\\0");
    default: break;
    }
    if (code == static_cast<unsigned char>(quote)) {
        append_char(out, '\\');
    } else if (code < 0x20U || code == 0x7FU) {
        constexpr std::string_view kHex = "0123456789ABCDEF";
        append(out, "\\x");
        append_char(out, static_cast<unsigned char>(kHex[code >> 4U]));
        code = static_cast<unsigned char>(kHex[code & 0xFU]);
    }
    append_char(out, code);
}

/// @brief Appends an integer.
/// @param out Receives the text.
/// @param is_negative Whether it is below zero.
/// @param magnitude Its distance from zero.
/// @param spec How to show it.
void append_integer(SlangString& out, bool is_negative, std::uint64_t magnitude,
                    const SlangFmtSpec* spec)
{
    constexpr std::string_view kDigits =
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    std::array<char, 64> buffer{};
    std::size_t first = buffer.size();
    const int radix = slang::runtime::radix_of(spec);
    if (radix == 62) {
        do {
            buffer[--first] = kDigits[magnitude % 62U];
            magnitude /= 62U;
        } while (magnitude != 0);
    } else {
        const auto end = std::to_chars(buffer.data(),
                                       buffer.data() + buffer.size(), magnitude,
                                       radix)
                             .ptr;
        const auto count = static_cast<std::size_t>(end - buffer.data());
        first = buffer.size() - count;
        std::memmove(buffer.data() + first, buffer.data(), count);
        if (spec->kind == 'X')
            std::ranges::transform(buffer, buffer.begin(), [](char c) {
                return c >= 'a' ? static_cast<char>(c - 'a' + 'A') : c;
            });
    }
    slang::runtime::append_number(
        out, is_negative, std::string_view(buffer).substr(first), radix, spec);
}

/// @brief Returns whether a byte starts a character in UTF-8.
/// @param byte Byte of a text.
/// @return `false` for the second and later bytes of one.
bool starts_character(char byte)
{
    return (static_cast<unsigned char>(byte) & 0xC0U) != 0x80U;
}

/// @brief Fills up what was written last.
/// @param out Text.
/// @param start Where the value begins.
/// @param spec Width, alignment, and fill character.
/// @param align Side that the value goes to when @p spec names none.
void pad(SlangString& out, std::size_t start, const SlangFmtSpec& spec,
         char align)
{
    if (spec.width == 0)
        return;
    const auto shown = static_cast<std::size_t>(std::count_if(
        out.data + start, out.data + out.length, starts_character));
    if (shown >= spec.width)
        return;
    if (spec.align != '\0')
        align = spec.align;
    const std::size_t missing = spec.width - shown;
    const std::size_t before =
        align == '<' ? 0 : (align == '^' ? missing / 2 : missing);
    // All of it goes behind the value, and then a part changes places with it.
    const std::size_t end = out.length;
    append_char(out, spec.fill);
    const std::size_t step = out.length - end;
    for (std::size_t i = 1; i < missing; ++i) {
        char* at = tail(out, step);
        std::memcpy(at, out.data + end, step);
        out.length += step;
    }
    std::rotate(out.data + start, out.data + end,
                out.data + end + before * step);
}

} // namespace

namespace slang::runtime {

void append(SlangString& out, std::string_view text)
{
    if (text.empty())
        return;
    std::memcpy(tail(out, text.size()), text.data(), text.size());
    out.length += text.size();
}

int radix_of(const SlangFmtSpec* spec)
{
    switch (spec != nullptr ? spec->kind : '\0') {
    case 'x':
    case 'X': return 16;
    case 'b': return 2;
    case 'o': return 8;
    case 'z': return 62;
    default: return 10;
    }
}

void append_number(SlangString& out, bool is_negative, std::string_view digits,
                   int radix, const SlangFmtSpec* spec, bool has_digits)
{
    const std::size_t start = out.length;
    if (is_negative)
        append_char(out, '-');
    if (spec == nullptr)
        return append(out, digits);
    if (!is_negative && (spec->sign == '+' || spec->sign == ' '))
        append_char(out, static_cast<unsigned char>(spec->sign));
    if (spec->alternate != 0 && radix != 10) {
        append_char(out, '0');
        append_char(out, static_cast<unsigned char>(spec->kind));
    }
    if (spec->zero_pad != 0 && has_digits) {
        const std::size_t shown = out.length - start + digits.size();
        for (std::size_t i = shown; i < spec->width; ++i)
            append_char(out, '0');
    }
    append(out, digits);
    pad(out, start, *spec, '>');
}

} // namespace slang::runtime

/// @cond
extern "C" {

void slang_rt_string_grow(SlangString* out, size_t min_cap)
{
    const std::size_t twice = out->cap > SIZE_MAX / 2 ? min_cap : out->cap * 2;
    const std::size_t cap = std::max({min_cap, twice, kSmallest});
    if (min_cap < out->length)
        slang_rt_panic("RT0003", "out of memory: the text is too long");
    if (out->region == nullptr) {
        slang_rt_profile_record_alloc(cap);
        out->data = static_cast<char*>(std::realloc(out->data, cap));
        if (out->data == nullptr)
            slang_rt_panic("RT0003", "out of memory growing a String");
    } else {
        auto* fresh =
            static_cast<char*>(slang_rt_region_alloc(out->region, cap, 1));
        if (out->length > 0)
            std::memcpy(fresh, out->data, out->length);
        slang_rt_region_free(out->region, out->data, out->cap);
        out->data = fresh;
    }
    out->cap = cap;
}

void slang_rt_fmt_pad(SlangString* out, size_t start, const SlangFmtSpec* spec)
{
    pad(*out, start, *spec, '<');
}

void slang_rt_fmt_i64(SlangString* out, int64_t value, const SlangFmtSpec* spec)
{
    const auto bits = static_cast<std::uint64_t>(value);
    append_integer(*out, value < 0, value < 0 ? ~bits + 1U : bits, spec);
}

void slang_rt_fmt_u64(SlangString* out, uint64_t value, const SlangFmtSpec* spec)
{
    append_integer(*out, false, value, spec);
}

void slang_rt_fmt_f64(SlangString* out, double value, const SlangFmtSpec* spec)
{
    const char kind = spec != nullptr ? spec->kind : '\0';
    const bool has_precision = spec != nullptr && spec->precision >= 0;
    const int precision = has_precision ? spec->precision : 6;
    const std::chars_format format =
        kind == 'e' || kind == 'E' ? std::chars_format::scientific
        : kind == 'f' || has_precision ? std::chars_format::fixed
                                       : std::chars_format::general;
    // The sign of a NaN depends on how the program was optimized.
    const bool is_negative = !std::isnan(value) && std::signbit(value);
    // The largest number has 309 digits before the point.
    std::array<char, 512> small;
    SlangString large{};
    char* first = small.data();
    std::size_t size = small.size();
    if (precision > 128) {
        size = 400 + static_cast<std::size_t>(precision);
        first = tail(large, size);
    }
    char* last =
        std::to_chars(first, first + size, std::fabs(value), format, precision)
            .ptr;
    if (kind == 'E')
        std::transform(first, last, first, [](char c) {
            return c >= 'a' ? static_cast<char>(c - 'a' + 'A') : c;
        });
    slang::runtime::append_number(
        *out, is_negative,
        std::string_view(first, static_cast<std::size_t>(last - first)), 10,
        spec, std::isfinite(value));
    std::free(large.data);
}

void slang_rt_fmt_str_repr(SlangString* out, const char* ptr, int64_t len)
{
    append_char(*out, '"');
    const std::string_view text(len > 0 ? ptr : "",
                                len > 0 ? static_cast<std::size_t>(len) : 0U);
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x80U)
            append_escaped(*out, byte, '"');
        else
            append(*out, {&c, 1});
    }
    append_char(*out, '"');
}

void slang_rt_fmt_char_repr(SlangString* out, uint32_t codepoint)
{
    append_char(*out, '\'');
    append_escaped(*out, codepoint, '\'');
    append_char(*out, '\'');
}

void slang_rt_fmt_ptr(SlangString* out, const void* ptr)
{
    constexpr SlangFmtSpec kAddress{.fill = ' ',
                                    .width = 0,
                                    .precision = -1,
                                    .align = '\0',
                                    .sign = '\0',
                                    .kind = 'x',
                                    .alternate = 1,
                                    .zero_pad = 0};
    append_integer(*out, false, reinterpret_cast<std::uintptr_t>(ptr),
                   &kAddress);
}

void slang_rt_fmt_any(SlangString* out, const SlangTypeDesc* desc, void* data,
                      int32_t repr)
{
    if (desc == nullptr)
        return append(*out, "()");
    desc->format(desc->is_boxed != 0 ? data : static_cast<void*>(&data), out,
                 repr);
}

void slang_rt_fmt_panic(SlangString* text, const char* code)
{
    append(*text, {"", 1}); // The message ends with a zero byte.
    slang_rt_panic(code, text->data);
    // Only a handler of a test lets the program go on.
    std::free(text->data);
    *text = SlangString{};
}

} // extern "C"
/// @endcond
