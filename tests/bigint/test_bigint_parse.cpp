#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <string_view>

#include "slang/bigint/bigint.hpp"

using slang::BigInt;
using slang::BigIntError;

TEST_CASE("BigInt parses decimal integers and rejects malformed inputs",
          "[bigint][parse]")
{
    CHECK(BigInt{}.is_zero());
    CHECK(BigInt{}.to_string() == "0");

    auto a = BigInt::parse("0");
    REQUIRE(a.has_value());
    CHECK(a->is_zero());

    auto neg_zero = BigInt::parse("-0");
    REQUIRE(neg_zero.has_value());
    CHECK(neg_zero->is_zero());
    CHECK_FALSE(neg_zero->is_negative());
    CHECK(neg_zero->to_string() == "0");

    auto padded = BigInt::parse("0000000000000000001234567890123456789");
    REQUIRE(padded.has_value());
    CHECK(padded->to_string() == "1234567890123456789");

    auto sep = BigInt::parse("-1_000_000_001");
    REQUIRE(sep.has_value());
    CHECK(sep->to_string() == "-1000000001");

    auto min_i64 = BigInt(std::numeric_limits<std::int64_t>::min());
    CHECK(min_i64.to_string() == "-9223372036854775808");

    for (std::string_view bad :
         {"", "+", "-", "_123", "123_", "1__2", "--1", "12a"}) {
        auto res = BigInt::parse(bad);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error() == BigIntError::InvalidFormat);
    }
}

TEST_CASE("BigInt parses 0b, 0o, 0x, and base-62 0z prefixed literals",
          "[bigint][parse]")
{
    CHECK(BigInt::parse("0b1010_0101")->to_string() == "165");
    CHECK(BigInt::parse("-0B1010")->to_string() == "-10");
    CHECK(BigInt::parse("-0b0")->to_string() == "0");

    CHECK(BigInt::parse("0o755")->to_string() == "493");
    CHECK(BigInt::parse("-0O77")->to_string() == "-63");

    CHECK(BigInt::parse("0xFF")->to_string() == "255");
    CHECK(BigInt::parse("0xff_00")->to_string() == "65280");
    CHECK(BigInt::parse("-0XFF")->to_string() == "-255");

    // 0z is base 62 with [0-9A-Za-z]: A=10, Z=35, a=36, z=61
    CHECK(BigInt::parse("0zA")->to_string() == "10");
    CHECK(BigInt::parse("0zZ")->to_string() == "35");
    CHECK(BigInt::parse("0za")->to_string() == "36");
    CHECK(BigInt::parse("0zz")->to_string() == "61");
    CHECK(BigInt::parse("0z10")->to_string() == "62");
    CHECK(BigInt::parse("-0Z10")->to_string() == "-62");
    CHECK(BigInt::parse("0z1_0z")->to_string() == "3905"); // 1*62^2 + 0*62 + 61
    CHECK(BigInt::parse("-0z0")->to_string() == "0");

    for (std::string_view bad : {"0b", "0b2", "0o8", "0x", "0x_1", "0z", "0z1_"}) {
        auto res = BigInt::parse(bad);
        REQUIRE_FALSE(res.has_value());
        CHECK(res.error() == BigIntError::InvalidFormat);
    }
}

TEST_CASE("BigInt parse_radix and to_string enforce bases 2..62 alphabets",
          "[bigint][parse]")
{
    CHECK(BigInt::parse_radix("-FF", 16)->to_string() == "-255");
    CHECK(BigInt::parse_radix("-1010", 2)->to_string() == "-10");
    CHECK(BigInt::parse_radix("-0", 16)->to_string() == "0");

    // Bases 11..36 strictly use [0-9A-Z] (lowercase rejected)
    CHECK(BigInt::parse_radix("10Z", 36)->to_string() == "1331");
    CHECK_FALSE(BigInt::parse_radix("ff", 16).has_value());
    CHECK_FALSE(BigInt::parse_radix("10z", 36).has_value());

    // Bases 37..62 add [a-z] for 36..61
    auto b37 = BigInt::parse_radix("a", 37);
    REQUIRE(b37.has_value());
    CHECK(b37->to_string() == "36");

    auto b62 = BigInt::parse_radix("-Simple9Z", 62);
    REQUIRE(b62.has_value());
    auto rt62 = b62->to_string(62);
    REQUIRE(rt62.has_value());
    CHECK(*rt62 == "-Simple9Z");

    CHECK(BigInt(255).to_string(16).value() == "FF");
    CHECK(BigInt(1331).to_string(36).value() == "10Z");
    CHECK(BigInt(61).to_string(62).value() == "z");

    CHECK(BigInt::parse_radix("10", 1).error() == BigIntError::InvalidRadix);
    CHECK(BigInt::parse_radix("10", 63).error() == BigIntError::InvalidRadix);
    CHECK(BigInt(10).to_string(1).error() == BigIntError::InvalidRadix);
    CHECK(BigInt(10).to_string(63).error() == BigIntError::InvalidRadix);
}
