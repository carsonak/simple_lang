#include <catch2/catch_test_macros.hpp>

#include "slang/bigint/bigint.hpp"

using slang::BigInt;

TEST_CASE("BigInt signed addition and compound assignment", "[bigint][add]")
{
    const auto a = BigInt::parse("999999999999999999999999999").value();
    CHECK((a + BigInt(1)).to_string() == "1000000000000000000000000000");

    const auto neg_a = BigInt::parse("-1000000000000000000").value();
    const auto pos_b = BigInt::parse("250000000000000000").value();
    CHECK((neg_a + pos_b).to_string() == "-750000000000000000");

    const BigInt cancel = a + (-a);
    CHECK(cancel.is_zero());
    CHECK_FALSE(cancel.is_negative());

    BigInt mutated = neg_a;
    mutated += BigInt::parse("1000000000000000005").value();
    CHECK(mutated == 5);
}

TEST_CASE("BigInt signed subtraction across limb boundaries", "[bigint][sub]")
{
    const auto big = BigInt::parse("1000000000000000000000000000").value();
    CHECK((big - BigInt(1)).to_string() == "999999999999999999999999999");
    CHECK((BigInt(1) - big).to_string() == "-999999999999999999999999999");

    const auto neg1 = BigInt::parse("-500000000000").value();
    const auto neg2 = BigInt::parse("-1200000000000").value();
    CHECK((neg1 - neg2).to_string() == "700000000000");

    const auto rand_a =
        BigInt::parse("1000000000000000000000000000000000000000000000000000000000000000000000000001")
            .value();
    const auto rand_b =
        BigInt::parse("-9999441221333333333311981638150106748104516603773060562016196762561")
            .value();
    CHECK((rand_a - rand_b).to_string() ==
          "1000000009999441221333333333311981638150106748104516603773060562016196762562");
}
