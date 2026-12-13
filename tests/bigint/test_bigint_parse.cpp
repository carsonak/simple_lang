#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>

#include "legacy_bi_test_helpers.hpp"

using slang_test::bi_str;
using slang_test::LegacyBiPtr;
using slang_test::make_bi;

TEST_CASE("BigInt legacy parsing base 10", "[bigint][parse]")
{
    ptrdiff_t processed = 0;

    auto a = make_bi("0", 10, &processed);
    CHECK(bi_str(a) == "0");
    CHECK(legacy_bi_iszero(a.get()));
    CHECK(processed == 1);

    auto b = make_bi("-0", 10, &processed);
    CHECK(bi_str(b) == "0");
    CHECK_FALSE(legacy_bi_is_negative(b.get()));

    auto c = make_bi("0000000000000000001234567890123456789", 10, &processed);
    CHECK(bi_str(c) == "1234567890123456789");

    auto d = make_bi("--+42", 10, &processed);
    CHECK(bi_str(d) == "42");

    auto e = make_bi("---1_000_000_001", 10, &processed);
    CHECK(bi_str(e) == "-1000000001");
}

TEST_CASE("BigInt legacy non-base-10 parsing preserves sign", "[bigint][parse]")
{
    auto h_pos = make_bi("FF", 16);
    CHECK(bi_str(h_pos) == "255");

    // Regression: negative non-base-10 parsing must preserve is_negative
    auto h_neg = make_bi("-FF", 16);
    CHECK(bi_str(h_neg) == "-255");
    CHECK(legacy_bi_is_negative(h_neg.get()));

    auto b_neg = make_bi("-1010", 2);
    CHECK(bi_str(b_neg) == "-10");

    auto z_neg = make_bi("-0", 16);
    CHECK(bi_str(z_neg) == "0");
    CHECK_FALSE(legacy_bi_is_negative(z_neg.get()));

    auto base36 = make_bi("10Z", 36);
    CHECK(bi_str(base36) == "1331"); // 1*36^2 + 0*36 + 35
}

TEST_CASE("BigInt legacy int_to_bi and bi_dup", "[bigint][parse]")
{
    auto n = make_bi(-9876543210LL);
    CHECK(bi_str(n) == "-9876543210");

    // Regression: int_to_bi reusing negative Bigint with non-negative int
    legacy_bi_set_int(n.get(), 42);
    CHECK(bi_str(n) == "42");
    CHECK_FALSE(legacy_bi_is_negative(n.get()));

    legacy_bi_set_int(n.get(), 0);
    CHECK(bi_str(n) == "0");
    CHECK_FALSE(legacy_bi_is_negative(n.get()));

    auto min_i64 = make_bi(std::numeric_limits<int64_t>::min());
    CHECK(bi_str(min_i64) == "-9223372036854775808");

    LegacyBiPtr dup(legacy_bi_dup(min_i64.get()));
    CHECK(bi_str(dup) == "-9223372036854775808");
}

TEST_CASE("BigInt legacy invalid inputs return null", "[bigint][parse]")
{
    CHECK(make_bi("", 10) == nullptr);
    CHECK(make_bi("_123", 10) == nullptr);
    CHECK(make_bi("123_", 10) == nullptr);
    CHECK(make_bi("12", 1) == nullptr);
    CHECK(make_bi("12", 37) == nullptr);
    CHECK(make_bi("2", 2) == nullptr);

    ptrdiff_t processed = 0;
    auto partial = make_bi("102", 2, &processed);
    CHECK(bi_str(partial) == "2");
    CHECK(processed == 2);
}
