#include <catch2/catch_test_macros.hpp>

#include "legacy_bi_test_helpers.hpp"

using slang_test::bi_str;
using slang_test::LegacyBiPtr;
using slang_test::make_bi;

TEST_CASE("BigInt legacy power edge cases", "[bigint][pow]")
{
    auto zero = make_bi("0");
    auto two = make_bi("2");
    auto neg_three = make_bi("-3");

    // 0^0 == 1
    LegacyBiPtr z0(legacy_bi_pow(zero.get(), 0));
    CHECK(bi_str(z0) == "1");

    // Regression: 0^n == 0 for n > 0
    LegacyBiPtr z1(legacy_bi_pow(zero.get(), 1));
    CHECK(bi_str(z1) == "0");
    LegacyBiPtr z5(legacy_bi_pow(zero.get(), 5));
    CHECK(bi_str(z5) == "0");

    LegacyBiPtr p100(legacy_bi_pow(two.get(), 100));
    CHECK(bi_str(p100) == "1267650600228229401496703205376");

    LegacyBiPtr neg_even(legacy_bi_pow(neg_three.get(), 4));
    CHECK(bi_str(neg_even) == "81");
    LegacyBiPtr neg_odd(legacy_bi_pow(neg_three.get(), 5));
    CHECK(bi_str(neg_odd) == "-243");
}

TEST_CASE("BigInt legacy floored division and exact negative multiples",
          "[bigint][div]")
{
    auto seven = make_bi("7");
    auto four = make_bi("4");
    auto neg_seven = make_bi("-7");
    auto neg_four = make_bi("-4");
    auto neg_eight = make_bi("-8");

    {
        auto dm = legacy_bi_divmod(neg_seven.get(), four.get());
        LegacyBiPtr q(dm.quotient);
        LegacyBiPtr r(dm.remainder);
        CHECK(bi_str(q) == "-2");
        CHECK(bi_str(r) == "1");
    }
    {
        auto dm = legacy_bi_divmod(seven.get(), neg_four.get());
        LegacyBiPtr q(dm.quotient);
        LegacyBiPtr r(dm.remainder);
        CHECK(bi_str(q) == "-2");
        CHECK(bi_str(r) == "-1");
    }
    {
        // Regression: exact negative multiple -8 / 4 == -2, rem == 0
        auto dm = legacy_bi_divmod(neg_eight.get(), four.get());
        LegacyBiPtr q(dm.quotient);
        LegacyBiPtr r(dm.remainder);
        CHECK(bi_str(q) == "-2");
        CHECK(bi_str(r) == "0");
        CHECK_FALSE(legacy_bi_is_negative(r.get()));
    }
    {
        // Regression: 0 / -4 == 0, rem == 0
        auto zero = make_bi("0");
        auto dm = legacy_bi_divmod(zero.get(), neg_four.get());
        LegacyBiPtr q(dm.quotient);
        LegacyBiPtr r(dm.remainder);
        CHECK(bi_str(q) == "0");
        CHECK(bi_str(r) == "0");
    }
}

TEST_CASE("BigInt legacy multi-limb division quotient estimation",
          "[bigint][div]")
{
    // Case where intermediate remainder has more limbs than divisor and
    // top limb of remainder < top limb of divisor:
    // divisor = 5000000001 (limbs: [1, 5]), dividend = 10000000000000000000 (limbs: [0, 0, 10])
    auto dividend = make_bi("10000000000000000000");
    auto divisor = make_bi("5000000001");
    auto dm = legacy_bi_divmod(dividend.get(), divisor.get());
    LegacyBiPtr q(dm.quotient);
    LegacyBiPtr r(dm.remainder);
    CHECK(bi_str(q) == "1999999999");
    CHECK(bi_str(r) == "3000000001");

    // Large 100-digit / 40-digit division identity check
    auto big_a = make_bi(
        "69875000000000000000000000005734985700000000000000002857623163728400"
        "00000000000094832000092487298347289104938000000000000000000000000000"
        "00283471111111111111120003333384999999999999999722222222225500000000"
        "00000000000000000000000000000000062643383279502884197");
    auto big_b = make_bi("1230998777777777777774376573322300000000");
    auto big_dm = legacy_bi_divmod(big_a.get(), big_b.get());
    LegacyBiPtr bq(big_dm.quotient);
    LegacyBiPtr br(big_dm.remainder);
    LegacyBiPtr qb(legacy_bi_mul(bq.get(), big_b.get()));
    LegacyBiPtr recon(legacy_bi_add(qb.get(), br.get()));
    CHECK(bi_str(recon) == bi_str(big_a));
    CHECK(legacy_bi_compare(br.get(), big_b.get()) < 0);
}
