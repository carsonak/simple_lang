/// @file
/// @brief UTF-8 string I/O and format-string builder (`f"..."`) runtime support.

#include "slang/runtime/runtime_abi.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "slang/bigint/bigint.hpp"

/// @cond
struct SlangFmtBuf {
    std::string data;
};

struct SlangBigInt {
    slang::BigInt value;
};

struct SlangString {
    char* data;
    std::size_t length;
    std::size_t capacity;
    SlangRegion* region; ///< Owner of this header and `data`; null for the heap.
};
/// @endcond

namespace {

/// @brief Parsed runtime format specification.
struct RtFmtSpec {
    char fill = ' ';
    char align = '\0';
    char sign = '\0';
    bool alt = false;
    bool zero_pad = false;
    std::optional<std::size_t> width;
    std::optional<std::size_t> precision;
    char type = '\0';
};

/// @brief Parses a validated `f"{expr:spec}"` specification string.
/// @param raw NUL-terminated spec text (may be empty or `nullptr`).
/// @return Parsed RtFmtSpec.
RtFmtSpec parse_rt_spec(const char* raw)
{
    RtFmtSpec s;
    if (raw == nullptr || *raw == '\0')
        return s;
    const std::string_view sv(raw);
    std::size_t i = 0;

    auto is_align = [](char c) { return c == '<' || c == '>' || c == '^'; };
    if (i + 1 < sv.size() && is_align(sv[i + 1])) {
        s.fill = sv[i];
        s.align = sv[i + 1];
        i += 2;
    } else if (i < sv.size() && is_align(sv[i])) {
        s.align = sv[i++];
    }

    if (i < sv.size() && (sv[i] == '+' || sv[i] == '-' || sv[i] == ' '))
        s.sign = sv[i++];
    if (i < sv.size() && sv[i] == '#') {
        s.alt = true;
        ++i;
    }
    if (i < sv.size() && sv[i] == '0') {
        s.zero_pad = true;
        ++i;
    }
    if (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
        std::size_t w = 0;
        while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
            w = (w * 10U) + static_cast<std::size_t>(sv[i] - '0');
            ++i;
        }
        s.width = w;
    }
    if (i < sv.size() && sv[i] == '.') {
        ++i;
        std::size_t p = 0;
        while (i < sv.size() && sv[i] >= '0' && sv[i] <= '9') {
            p = (p * 10U) + static_cast<std::size_t>(sv[i] - '0');
            ++i;
        }
        s.precision = p;
    }
    if (i < sv.size())
        s.type = sv[i];
    return s;
}

/// @brief Applies alignment and width padding to @p body and appends to @p out.
/// @param out Destination buffer.
/// @param body Formatted text without padding.
/// @param spec Parsed format spec.
/// @param default_right `true` for numeric values (default right-aligned), `false` for text.
void append_padded(std::string& out, std::string_view body,
                   const RtFmtSpec& spec, bool default_right)
{
    if (!spec.width.has_value() || body.size() >= *spec.width) {
        out.append(body);
        return;
    }
    const std::size_t pad = *spec.width - body.size();
    const char fill = (spec.zero_pad && spec.align == '\0') ? '0' : spec.fill;
    const char align =
        spec.align != '\0' ? spec.align : (default_right ? '>' : '<');

    if (align == '<') {
        out.append(body);
        out.append(pad, fill);
    } else if (align == '^') {
        const std::size_t left = pad / 2;
        const std::size_t right = pad - left;
        out.append(left, fill);
        out.append(body);
        out.append(right, fill);
    } else {
        out.append(pad, fill);
        out.append(body);
    }
}

/// @brief Formats any BigInt magnitude and sign according to @p spec (`d`, `x`, `X`, `b`, `o`, `z`).
/// @param v BigInt value.
/// @param spec Parsed format spec.
/// @return Formatted string prior to outer padding.
std::string format_bigint_body(const slang::BigInt& v, const RtFmtSpec& spec)
{
    int radix = 10;
    bool lowercase_hex = false;
    std::string prefix;
    switch (spec.type) {
    case 'x':
        radix = 16;
        lowercase_hex = true;
        if (spec.alt) prefix = "0x";
        break;
    case 'X':
        radix = 16;
        if (spec.alt) prefix = "0X";
        break;
    case 'b':
        radix = 2;
        if (spec.alt) prefix = "0b";
        break;
    case 'o':
        radix = 8;
        if (spec.alt) prefix = "0o";
        break;
    case 'z':
        radix = 62;
        if (spec.alt) prefix = "0z";
        break;
    default: radix = 10; break;
    }

    const bool neg = v.is_negative();
    auto raw = v.abs().to_string(radix);
    std::string digits = raw ? std::move(*raw) : std::string("0");
    if (lowercase_hex) {
        for (char& c : digits) {
            if (c >= 'A' && c <= 'F')
                c = static_cast<char>(c - 'A' + 'a');
        }
    }

    std::string sign_str;
    if (neg)
        sign_str = "-";
    else if (spec.sign == '+')
        sign_str = "+";
    else if (spec.sign == ' ')
        sign_str = " ";

    return sign_str + prefix + digits;
}

/// @brief Encodes a Unicode scalar code point as UTF-8.
/// @param cp Scalar value.
/// @return UTF-8 string.
std::string encode_utf8(uint32_t cp)
{
    std::string out;
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
    return out;
}

/// @brief Allocates bytes that are never freed but stay reachable.
///
/// Each thread carves strings out of its own block, so nothing but
/// a new block is shared. Blocks are linked from a root: they are a deliberate cost of
/// formatting outside a region, not a leak.
/// @param size Number of bytes.
/// @return Memory, or `nullptr` when out of memory.
char* alloc_permanent(std::size_t size)
{
    struct Block {
        Block* next;
    };
    static constinit std::atomic<Block*> blocks{nullptr};
    static constexpr std::size_t kBlockSize = 16 * 1024;
    thread_local char* free_space = nullptr;
    thread_local std::size_t free_size = 0;

    if (size > free_size) {
        const bool is_large = size > kBlockSize / 4;
        const std::size_t capacity = is_large ? size : kBlockSize;
        auto* block =
            static_cast<Block*>(std::malloc(sizeof(Block) + capacity));
        if (block == nullptr)
            return nullptr;
        block->next = blocks.load(std::memory_order_relaxed);
        while (!blocks.compare_exchange_weak(block->next, block,
                                             std::memory_order_release,
                                             std::memory_order_relaxed)) {
        }
        char* const bytes = reinterpret_cast<char*>(block + 1);
        if (is_large)
            return bytes;
        free_space = bytes;
        free_size = capacity;
    }
    char* const result = free_space;
    free_space += size;
    free_size -= size;
    return result;
}

/// @brief Allocates from the region of a string, or the heap.
/// @return Memory; the program stops when there is none.
void* string_alloc(SlangRegion* region, std::size_t size, std::size_t align)
{
    void* out = region != nullptr
                    ? slang_rt_region_alloc(region, size, align)
                    : std::malloc(size);
    if (out == nullptr)
        slang_rt_panic("RT0003", "out of memory growing a String");
    return out;
}

/// @brief Appends bytes, which may point into the string itself.
void string_append(SlangString& s, const char* ptr, std::size_t len)
{
    if (len == 0)
        return;
    if (len > s.capacity - s.length) {
        std::size_t capacity = std::max<std::size_t>(s.capacity * 2, 16);
        capacity = std::max(capacity, s.length + len);
        auto* grown =
            static_cast<char*>(string_alloc(s.region, capacity, 1));
        if (s.length > 0)
            std::memcpy(grown, s.data, s.length);
        // Copied before the old block, which `ptr` may point into, is freed.
        std::memcpy(grown + s.length, ptr, len);
        if (s.region == nullptr)
            std::free(s.data);
        s.data = grown;
        s.capacity = capacity;
    } else {
        std::memmove(s.data + s.length, ptr, len);
    }
    s.length += len;
}

/// @brief Stores process-wide CLI arguments for `std.env.args()`.
struct ProcessArgsStore {
    std::mutex mu;
    std::vector<std::string> args;
};

/// @brief Returns the process-wide ProcessArgsStore singleton.
/// @return Reference to ProcessArgsStore.
ProcessArgsStore& process_args_store()
{
    static ProcessArgsStore store;
    return store;
}

} // namespace

/// @cond
extern "C" {

SlangFmtBuf* slang_rt_fmt_begin(void) { return new SlangFmtBuf{}; }

void slang_rt_fmt_str(SlangFmtBuf* buf, const char* ptr, int64_t len,
                      const char* spec)
{
    if (buf == nullptr)
        return;
    const std::string_view sv(
        ptr != nullptr && len > 0 ? ptr : "",
        len > 0 ? static_cast<std::size_t>(len) : 0U);
    append_padded(buf->data, sv, parse_rt_spec(spec), false);
}

void slang_rt_fmt_str_repr(SlangFmtBuf* buf, const char* ptr, int64_t len)
{
    if (buf == nullptr)
        return;
    const std::string_view sv(
        ptr != nullptr && len > 0 ? ptr : "",
        len > 0 ? static_cast<std::size_t>(len) : 0U);
    buf->data.push_back('"');
    for (const unsigned char uc : sv) {
        switch (uc) {
        case '"': buf->data.append("\\\""); break;
        case '\\': buf->data.append("\\\\"); break;
        case '\n': buf->data.append("\\n"); break;
        case '\r': buf->data.append("\\r"); break;
        case '\t': buf->data.append("\\t"); break;
        case '\0': buf->data.append("\\0"); break;
        default:
            if (uc < 0x20U || uc == 0x7FU) {
                char hex[5];
                std::snprintf(hex, sizeof(hex), "\\x%02X",
                              static_cast<unsigned>(uc));
                buf->data.append(hex);
            } else {
                buf->data.push_back(static_cast<char>(uc));
            }
            break;
        }
    }
    buf->data.push_back('"');
}

void slang_rt_fmt_char_repr(SlangFmtBuf* buf, uint32_t codepoint)
{
    if (buf == nullptr)
        return;
    buf->data.push_back('\'');
    switch (codepoint) {
    case '\'': buf->data.append("\\'"); break;
    case '\\': buf->data.append("\\\\"); break;
    case '\n': buf->data.append("\\n"); break;
    case '\r': buf->data.append("\\r"); break;
    case '\t': buf->data.append("\\t"); break;
    case '\0': buf->data.append("\\0"); break;
    default:
        if (codepoint < 0x20U || codepoint == 0x7FU) {
            char hex[5];
            std::snprintf(hex, sizeof(hex), "\\x%02X",
                          static_cast<unsigned>(codepoint));
            buf->data.append(hex);
        } else {
            buf->data.append(encode_utf8(codepoint));
        }
        break;
    }
    buf->data.push_back('\'');
}

void slang_rt_fmt_ptr(SlangFmtBuf* buf, const void* ptr)
{
    if (buf == nullptr)
        return;
    char tmp[32];
    const int n = std::snprintf(tmp, sizeof(tmp), "0x%llx",
                                static_cast<unsigned long long>(
                                    reinterpret_cast<uintptr_t>(ptr)));
    if (n > 0)
        buf->data.append(tmp, static_cast<std::size_t>(n));
}

void slang_rt_fmt_print(SlangFmtBuf* buf, int32_t newline, int32_t to_stderr)
{
    if (buf == nullptr)
        return;
    FILE* stream = (to_stderr != 0) ? stderr : stdout;
    if (!buf->data.empty())
        std::fwrite(buf->data.data(), 1, buf->data.size(), stream);
    if (newline != 0)
        std::fputc('\n', stream);
    std::fflush(stream);
    delete buf;
}

SlangStr slang_rt_fmt_finish_in_region(SlangFmtBuf* buf, SlangRegion* region)
{
    if (buf == nullptr)
        return SlangStr{.ptr = "", .len = 0};
    if (region == nullptr)
        return slang_rt_fmt_finish(buf);
    const std::size_t len = buf->data.size();
    char* copy =
        static_cast<char*>(slang_rt_region_alloc(region, len + 1U, 1U));
    if (copy == nullptr) {
        delete buf;
        slang_rt_panic("RT0003", "out of memory finalizing region format string");
        return SlangStr{.ptr = "", .len = 0};
    }
    if (len > 0)
        std::memcpy(copy, buf->data.data(), len);
    copy[len] = '\0';
    delete buf;
    return SlangStr{.ptr = copy, .len = static_cast<int64_t>(len)};
}

void slang_rt_fmt_i64(SlangFmtBuf* buf, int64_t value, const char* spec)
{
    if (buf == nullptr)
        return;
    const RtFmtSpec s = parse_rt_spec(spec);
    const std::string body = format_bigint_body(slang::BigInt(value), s);
    append_padded(buf->data, body, s, true);
}

void slang_rt_fmt_u64(SlangFmtBuf* buf, uint64_t value, const char* spec)
{
    if (buf == nullptr)
        return;
    const RtFmtSpec s = parse_rt_spec(spec);
    const std::string body =
        format_bigint_body(slang::BigInt::from_u64(value), s);
    append_padded(buf->data, body, s, true);
}

void slang_rt_fmt_f64(SlangFmtBuf* buf, double value, const char* spec)
{
    if (buf == nullptr)
        return;
    const RtFmtSpec s = parse_rt_spec(spec);
    const int prec =
        s.precision.has_value() ? static_cast<int>(*s.precision) : 6;
    char tmp[128];
    int n = 0;
    if (s.type == 'e')
        n = std::snprintf(tmp, sizeof(tmp), "%.*e", prec, value);
    else if (s.type == 'E')
        n = std::snprintf(tmp, sizeof(tmp), "%.*E", prec, value);
    else if (s.type == 'f' || s.precision.has_value())
        n = std::snprintf(tmp, sizeof(tmp), "%.*f", prec, value);
    else
        n = std::snprintf(tmp, sizeof(tmp), "%g", value);

    std::string body(tmp, n > 0 ? static_cast<std::size_t>(n) : 0U);
    if (!std::signbit(value)) {
        if (s.sign == '+') body.insert(body.begin(), '+');
        else if (s.sign == ' ') body.insert(body.begin(), ' ');
    }
    append_padded(buf->data, body, s, true);
}

void slang_rt_fmt_char(SlangFmtBuf* buf, uint32_t codepoint, const char* spec)
{
    if (buf == nullptr)
        return;
    const std::string utf8 = encode_utf8(codepoint);
    append_padded(buf->data, utf8, parse_rt_spec(spec), false);
}

void slang_rt_fmt_bool(SlangFmtBuf* buf, int32_t value, const char* spec)
{
    if (buf == nullptr)
        return;
    append_padded(buf->data, value != 0 ? "true" : "false", parse_rt_spec(spec),
                  false);
}

void slang_rt_fmt_bigint(SlangFmtBuf* buf, const SlangBigInt* value,
                         const char* spec)
{
    if (buf == nullptr || value == nullptr)
        return;
    const RtFmtSpec s = parse_rt_spec(spec);
    const std::string body = format_bigint_body(value->value, s);
    append_padded(buf->data, body, s, true);
}

SlangStr slang_rt_fmt_finish(SlangFmtBuf* buf)
{
    if (buf == nullptr)
        return SlangStr{.ptr = "", .len = 0};
    const std::size_t len = buf->data.size();
    char* copy = alloc_permanent(len + 1);
    if (copy == nullptr) {
        delete buf;
        slang_rt_panic("RT0003", "out of memory finalizing format string");
        return SlangStr{.ptr = "", .len = 0};
    }
    if (len > 0)
        std::memcpy(copy, buf->data.data(), len);
    copy[len] = '\0';
    delete buf;
    return SlangStr{.ptr = copy, .len = static_cast<int64_t>(len)};
}

SlangString* slang_rt_string_new(const char* ptr, int64_t len,
                                 SlangRegion* region)
{
    auto* out = static_cast<SlangString*>(
        string_alloc(region, sizeof(SlangString), alignof(SlangString)));
    *out = SlangString{
        .data = nullptr, .length = 0, .capacity = 0, .region = region};
    if (len > 0)
        string_append(*out, ptr, static_cast<std::size_t>(len));
    return out;
}

void slang_rt_string_push(SlangString* s, const char* ptr, int64_t len)
{
    if (s != nullptr && len > 0)
        string_append(*s, ptr, static_cast<std::size_t>(len));
}

void slang_rt_string_push_char(SlangString* s, uint32_t codepoint)
{
    if (s == nullptr)
        return;
    const std::string utf8 = encode_utf8(codepoint);
    string_append(*s, utf8.data(), utf8.size());
}

void slang_rt_string_clear(SlangString* s)
{
    if (s != nullptr)
        s->length = 0;
}

SlangStr slang_rt_string_view(const SlangString* s)
{
    if (s == nullptr || s->data == nullptr)
        return SlangStr{.ptr = "", .len = 0};
    return SlangStr{.ptr = s->data, .len = static_cast<int64_t>(s->length)};
}

void slang_rt_string_drop(SlangString* s)
{
    if (s == nullptr || s->region != nullptr)
        return;
    std::free(s->data);
    std::free(s);
}

void slang_rt_print_str(const char* ptr, int64_t len)
{
    if (ptr != nullptr && len > 0)
        std::fwrite(ptr, 1, static_cast<std::size_t>(len), stdout);
}

void slang_rt_println_str(const char* ptr, int64_t len)
{
    slang_rt_print_str(ptr, len);
    std::fputc('\n', stdout);
}

void slang_rt_eprint_str(const char* ptr, int64_t len)
{
    if (ptr != nullptr && len > 0)
        std::fwrite(ptr, 1, static_cast<std::size_t>(len), stderr);
}

void slang_rt_eprintln_str(const char* ptr, int64_t len)
{
    slang_rt_eprint_str(ptr, len);
    std::fputc('\n', stderr);
}

void slang_rt_println_i64(int64_t value)
{
    std::printf("%lld\n", static_cast<long long>(value));
}

void slang_rt_set_args(int32_t argc, const char* const* argv)
{
    auto& store = process_args_store();
    std::lock_guard lock(store.mu);
    store.args.clear();
    if (argv == nullptr || argc <= 0)
        return;
    store.args.reserve(static_cast<std::size_t>(argc));
    for (int32_t i = 0; i < argc; ++i)
        store.args.emplace_back(argv[i] != nullptr ? argv[i] : "");
}

int64_t slang_rt_args_count(void)
{
    auto& store = process_args_store();
    std::lock_guard lock(store.mu);
    return static_cast<int64_t>(store.args.size());
}

SlangStr slang_rt_arg_at(int64_t index)
{
    auto& store = process_args_store();
    std::lock_guard lock(store.mu);
    if (index < 0 || static_cast<std::size_t>(index) >= store.args.size())
        return SlangStr{.ptr = "", .len = 0};
    const auto& s = store.args[static_cast<std::size_t>(index)];
    return SlangStr{.ptr = s.c_str(), .len = static_cast<int64_t>(s.size())};
}

} // extern "C"
/// @endcond
