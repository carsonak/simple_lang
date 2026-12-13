#include <catch2/catch_test_macros.hpp>

#include "legacy_bi_test_helpers.hpp"

using slang_test::bi_str;
using slang_test::LegacyBiPtr;
using slang_test::make_bi;

TEST_CASE("BigInt legacy comparisons", "[bigint][compare]")
{
    auto zero = make_bi("0");
    auto pos1 = make_bi("1000000000000000000");
    auto pos2 = make_bi("999999999999999999");
    auto neg1 = make_bi("-1000000000000000000");
    auto neg2 = make_bi("-999999999999999999");

    CHECK(legacy_bi_compare(zero.get(), zero.get()) == 0);
    CHECK(legacy_bi_compare(pos1.get(), pos2.get()) > 0);
    CHECK(legacy_bi_compare(pos2.get(), pos1.get()) < 0);
    CHECK(legacy_bi_compare(neg1.get(), neg2.get()) < 0);
    CHECK(legacy_bi_compare(neg2.get(), neg1.get()) > 0);
    CHECK(legacy_bi_compare(neg1.get(), pos2.get()) < 0);
    CHECK(legacy_bi_compare(pos2.get(), neg1.get()) > 0);

    CHECK(legacy_bi_compare_int(pos1.get(), 42) > 0);
    CHECK(legacy_bi_compare_int(neg1.get(), -42) < 0);
    auto exact = make_bi("-123456789");
    CHECK(legacy_bi_compare_int(exact.get(), -123456789) == 0);
}

TEST_CASE("BigInt legacy limb shifts", "[bigint][shift]")
{
    auto a = make_bi("123456789");
    LegacyBiPtr l1(legacy_bi_shift_l(a.get(), 1));
    CHECK(bi_str(l1) == "123456789000000000");

    LegacyBiPtr l2(legacy_bi_shift_l(a.get(), 2));
    CHECK(bi_str(l2) == "123456789000000000000000000");

    LegacyBiPtr r1(legacy_bi_shift_r(l2.get(), 1));
    CHECK(bi_str(r1) == "123456789000000000");

    LegacyBiPtr r_over(legacy_bi_shift_r(a.get(), 5));
    CHECK(bi_str(r_over) == "0");

    auto neg = make_bi("-42");
    LegacyBiPtr neg_l1(legacy_bi_shift_l(neg.get(), 1));
    CHECK(bi_str(neg_l1) == "-42000000000");

    LegacyBiPtr neg_r_over(legacy_bi_shift_r(neg_l1.get(), 2));
    CHECK(bi_str(neg_r_over) == "0");
    CHECK_FALSE(legacy_bi_is_negative(neg_r_over.get()));
}
