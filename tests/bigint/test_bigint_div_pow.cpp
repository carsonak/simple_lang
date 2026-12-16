#include <catch2/catch_test_macros.hpp>

#include "slang/bigint/bigint.hpp"

using slang::BigInt;
using slang::BigIntError;

TEST_CASE("BigInt exponentiation edge cases and errors", "[bigint][pow]")
{
    CHECK(BigInt(0).checked_pow(0).value() == 1);
    CHECK(BigInt(0).checked_pow(1).value() == 0);
    CHECK(BigInt(0).checked_pow(5).value() == 0);

    CHECK(BigInt(2).checked_pow(100).value().to_string() ==
          "1267650600228229401496703205376");
    CHECK(BigInt(-3).checked_pow(4).value() == 81);
    CHECK(BigInt(-3).checked_pow(5).value() == -243);

    auto neg_exp = BigInt(2).checked_pow(-1);
    REQUIRE_FALSE(neg_exp.has_value());
    CHECK(neg_exp.error() == BigIntError::NegativeExponent);

    const BigInt huge = BigInt(2).checked_pow(70).value();
    CHECK(BigInt(2).checked_pow(BigInt(10), 10).value() == 1024);
    CHECK(BigInt(2).checked_pow(BigInt(11), 10).error() ==
          BigIntError::Overflow);
    CHECK(BigInt(2).checked_pow(huge, 1000).error() == BigIntError::Overflow);
    CHECK(BigInt(2).checked_pow(-huge, 1000).error() ==
          BigIntError::NegativeExponent);
    CHECK(BigInt(0).checked_pow(huge, 10).value() == 0);
    CHECK(BigInt(0).checked_pow(BigInt(0), 10).value() == 1);
    CHECK(BigInt(1).checked_pow(huge, 10).value() == 1);
    CHECK(BigInt(-1).checked_pow(huge, 10).value() == 1);
    CHECK(BigInt(-1).checked_pow(huge + BigInt(1), 10).value() == -1);
}

TEST_CASE("BigInt truncated vs floored division and remainder", "[bigint][div]")
{
    const BigInt seven(7);
    const BigInt four(4);
    const BigInt neg_seven(-7);
    const BigInt neg_four(-4);
    const BigInt neg_eight(-8);

    // Truncated division (matches Go / C++ / LLVM sdiv/srem)
    {
        auto dm = neg_seven.checked_divmod(four).value();
        CHECK(dm.quotient == -1);
        CHECK(dm.remainder == -3);
        CHECK(dm.quotient * four + dm.remainder == neg_seven);
    }
    {
        auto dm = seven.checked_divmod(neg_four).value();
        CHECK(dm.quotient == -1);
        CHECK(dm.remainder == 3);
        CHECK(dm.quotient * neg_four + dm.remainder == seven);
    }
    {
        auto dm = neg_eight.checked_divmod(four).value();
        CHECK(dm.quotient == -2);
        CHECK(dm.remainder.is_zero());
        CHECK_FALSE(dm.remainder.is_negative());
    }

    // Floored division (remainder matches sign of divisor)
    {
        auto dm = neg_seven.checked_divmod_floor(four).value();
        CHECK(dm.quotient == -2);
        CHECK(dm.remainder == 1);
    }
    {
        auto dm = seven.checked_divmod_floor(neg_four).value();
        CHECK(dm.quotient == -2);
        CHECK(dm.remainder == -1);
    }
    {
        auto dm = neg_eight.checked_divmod_floor(four).value();
        CHECK(dm.quotient == -2);
        CHECK(dm.remainder.is_zero());
        CHECK_FALSE(dm.remainder.is_negative());
    }

    CHECK(seven.checked_divmod(BigInt(0)).error() == BigIntError::DivisionByZero);
    CHECK(BigInt(0).checked_div(neg_four).value().is_zero());
    CHECK(BigInt(0).checked_mod(neg_four).value().is_zero());
}

TEST_CASE("BigInt Knuth multi-limb division identity on large numbers",
          "[bigint][div]")
{
    const auto dividend = BigInt::parse("10000000000000000000").value();
    const auto divisor = BigInt::parse("5000000001").value();
    const auto dm = dividend.checked_divmod(divisor).value();
    CHECK(dm.quotient.to_string() == "1999999999");
    CHECK(dm.remainder.to_string() == "3000000001");

    const auto big_a =
        BigInt::parse(
            "6987500000000000000000000000573498570000000000000000285762316372"
            "8400000000000000948320000924872983472891049380000000000000000000"
            "0000000000002834711111111111111200033333849999999999999997222222"
            "222255000000000000000000000000000000000000000062643383279502884197")
            .value();
    const auto big_b =
        BigInt::parse("1230998777777777777774376573322300000000").value();
    const auto big_dm = big_a.checked_divmod(big_b).value();
    CHECK(big_dm.quotient * big_b + big_dm.remainder == big_a);
    CHECK(big_dm.remainder < big_b);
}
