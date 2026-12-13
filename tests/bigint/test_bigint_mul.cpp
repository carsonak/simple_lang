#include <catch2/catch_test_macros.hpp>

#include <string>

#include "slang/bigint/bigint.hpp"

using slang::BigInt;

TEST_CASE("BigInt signed multiplication and zeros", "[bigint][mul]")
{
    const auto big = BigInt::parse("123456789012345678901234567890").value();
    const BigInt zero_prod = BigInt(0) * (-big);
    CHECK(zero_prod.is_zero());
    CHECK_FALSE(zero_prod.is_negative());

    const auto a = BigInt::parse("-999999999999999999").value();
    const auto b = BigInt::parse("888888888888888888").value();
    CHECK((a * b).to_string() == "-888888888888888887111111111111111112");
    CHECK((a * (-b)).to_string() == "888888888888888887111111111111111112");
}

TEST_CASE("BigInt Karatsuba 1000+ digit multiplication", "[bigint][mul]")
{
    const auto a = BigInt::parse("1" + std::string(499, '0')).value();
    const auto b = BigInt::parse("9" + std::string(499, '0')).value();
    CHECK((a * b).to_string() == "9" + std::string(998, '0'));

    // (10^500 - 1)^2 = 10^1000 - 2*10^500 + 1
    const auto nines = BigInt::parse(std::string(500, '9')).value();
    BigInt sq = nines;
    sq *= nines;
    const std::string expected =
        std::string(499, '9') + "8" + std::string(499, '0') + "1";
    CHECK(sq.to_string() == expected);
}
