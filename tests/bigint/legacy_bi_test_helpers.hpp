#ifndef TESTS_BIGINT_LEGACY_HELPERS_HPP
#define TESTS_BIGINT_LEGACY_HELPERS_HPP

#include <catch2/catch_test_macros.hpp>

#include <memory>
#include <string>

#include "legacy_c_bridge.h"

namespace slang_test {

struct LegacyBiDeleter {
    void operator()(LegacyBigint* ptr) const noexcept
    {
        legacy_bi_delete(ptr);
    }
};

using LegacyBiPtr = std::unique_ptr<LegacyBigint, LegacyBiDeleter>;

inline LegacyBiPtr make_bi(const char* s, unsigned int base = 10,
                           ptrdiff_t* processed = nullptr)
{
    return LegacyBiPtr(legacy_bi_new(s, base, processed));
}

inline LegacyBiPtr make_bi(int64_t v)
{
    return LegacyBiPtr(legacy_bi_from_int(v));
}

inline std::string bi_str(const LegacyBigint* p)
{
    REQUIRE(p != nullptr);
    char* raw = legacy_bi_tostr(p);
    REQUIRE(raw != nullptr);
    std::string out(raw);
    legacy_free_str(raw);
    return out;
}

inline std::string bi_str(const LegacyBiPtr& p) { return bi_str(p.get()); }

} // namespace slang_test

#endif // TESTS_BIGINT_LEGACY_HELPERS_HPP
