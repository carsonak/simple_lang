#include <catch2/catch_test_macros.hpp>

#include "legacy_bi_test_helpers.hpp"

using slang_test::bi_str;
using slang_test::LegacyBiPtr;
using slang_test::make_bi;

TEST_CASE("BigInt legacy addition", "[bigint][add]")
{
    auto a = make_bi("999999999999999999999999999");
    auto one = make_bi("1");
    LegacyBiPtr sum(legacy_bi_add(a.get(), one.get()));
    CHECK(bi_str(sum) == "1000000000000000000000000000");

    auto neg_a = make_bi("-1000000000000000000");
    auto pos_b = make_bi("250000000000000000");
    LegacyBiPtr mixed(legacy_bi_add(neg_a.get(), pos_b.get()));
    CHECK(bi_str(mixed) == "-750000000000000000");

    LegacyBiPtr cancel(legacy_bi_add(a.get(), make_bi("-999999999999999999999999999").get()));
    CHECK(bi_str(cancel) == "0");
    CHECK_FALSE(legacy_bi_is_negative(cancel.get()));

    LegacyBiPtr add_i(legacy_bi_add_int(neg_a.get(), 1000000000000000005LL));
    CHECK(bi_str(add_i) == "5");
}

TEST_CASE("BigInt legacy subtraction", "[bigint][sub]")
{
    auto big = make_bi("1000000000000000000000000000");
    auto one = make_bi("1");
    LegacyBiPtr d1(legacy_bi_sub(big.get(), one.get()));
    CHECK(bi_str(d1) == "999999999999999999999999999");

    LegacyBiPtr d2(legacy_bi_sub(one.get(), big.get()));
    CHECK(bi_str(d2) == "-999999999999999999999999999");

    auto neg1 = make_bi("-500000000000");
    auto neg2 = make_bi("-1200000000000");
    LegacyBiPtr d3(legacy_bi_sub(neg1.get(), neg2.get()));
    CHECK(bi_str(d3) == "700000000000");

    auto rand_a = make_bi("1000000000000000000000000000000000000000000000000000000000000000000000000001");
    auto rand_b = make_bi("-9999441221333333333311981638150106748104516603773060562016196762561");
    LegacyBiPtr rand_sub(legacy_bi_sub(rand_a.get(), rand_b.get()));
    CHECK(bi_str(rand_sub) ==
          "1000000009999441221333333333311981638150106748104516603773060562016196762562");
}
