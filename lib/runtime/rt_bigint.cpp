/// @file
/// @brief Runtime `extern "C"` bridge wrapping slang::BigInt for compiled code.

#include "slang/runtime/runtime_abi.h"

#include <charconv>
#include <string>

#include "slang/bigint/bigint.hpp"

/// @cond
struct SlangBigInt {
    slang::BigInt value;
};

extern "C" {

SlangBigInt* slang_rt_bigint_from_i64(int64_t value)
{
    return new SlangBigInt{.value = slang::BigInt(value)};
}

SlangBigInt* slang_rt_bigint_from_str(const char* text)
{
    if (text == nullptr)
        return new SlangBigInt{.value = slang::BigInt{}};
    auto parsed = slang::BigInt::parse(text);
    if (!parsed) {
        slang_rt_panic("RT0004", "invalid bigint literal at runtime");
        return new SlangBigInt{.value = slang::BigInt{}};
    }
    return new SlangBigInt{.value = std::move(*parsed)};
}

SlangBigInt* slang_rt_bigint_clone(const SlangBigInt* src)
{
    if (src == nullptr)
        return new SlangBigInt{.value = slang::BigInt{}};
    return new SlangBigInt{.value = src->value};
}

void slang_rt_bigint_drop(SlangBigInt* val) { delete val; }

SlangBigInt* slang_rt_bigint_add(const SlangBigInt* a, const SlangBigInt* b)
{
    return new SlangBigInt{.value = a->value + b->value};
}

SlangBigInt* slang_rt_bigint_sub(const SlangBigInt* a, const SlangBigInt* b)
{
    return new SlangBigInt{.value = a->value - b->value};
}

SlangBigInt* slang_rt_bigint_mul(const SlangBigInt* a, const SlangBigInt* b)
{
    return new SlangBigInt{.value = a->value * b->value};
}

SlangBigInt* slang_rt_bigint_div(const SlangBigInt* a, const SlangBigInt* b)
{
    auto res = a->value.checked_div(b->value);
    if (!res) {
        slang_rt_panic("RT0001", "bigint division by zero");
        return new SlangBigInt{.value = slang::BigInt{}};
    }
    return new SlangBigInt{.value = std::move(*res)};
}

SlangBigInt* slang_rt_bigint_mod(const SlangBigInt* a, const SlangBigInt* b)
{
    auto res = a->value.checked_mod(b->value);
    if (!res) {
        slang_rt_panic("RT0001", "bigint modulo by zero");
        return new SlangBigInt{.value = slang::BigInt{}};
    }
    return new SlangBigInt{.value = std::move(*res)};
}

SlangBigInt* slang_rt_bigint_pow(const SlangBigInt* base, int64_t exp)
{
    auto res = base->value.checked_pow(exp);
    if (!res) {
        slang_rt_panic("RT0005", "negative exponent in bigint exponentiation");
        return new SlangBigInt{.value = slang::BigInt{}};
    }
    return new SlangBigInt{.value = std::move(*res)};
}

SlangBigInt* slang_rt_bigint_neg(const SlangBigInt* a)
{
    return new SlangBigInt{.value = -(a->value)};
}

int32_t slang_rt_bigint_cmp(const SlangBigInt* a, const SlangBigInt* b)
{
    const auto ord = a->value <=> b->value;
    if (ord < 0) return -1;
    if (ord > 0) return 1;
    return 0;
}

int64_t slang_rt_bigint_to_i64(const SlangBigInt* a)
{
    if (a == nullptr)
        return 0;
    if (auto v = a->value.to_i64())
        return *v;
    const auto words = a->value.to_twos_complement_words(64);
    return words.empty() ? 0 : static_cast<int64_t>(words[0]);
}

int64_t slang_rt_i64_pow(int64_t base, int64_t exp)
{
    if (exp < 0) {
        slang_rt_panic("RT0005", "negative integer exponent");
        return 0;
    }
    int64_t acc = 1;
    int64_t b = base;
    uint64_t e = static_cast<uint64_t>(exp);
    while (e > 0) {
        if ((e & 1ULL) != 0ULL)
            acc *= b;
        e >>= 1U;
        if (e > 0)
            b *= b;
    }
    return acc;
}

} // extern "C"
/// @endcond
