#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <string>

#include "slang/bigint/bigint.hpp"

using slang::BigInt;
using slang::BigIntError;

TEST_CASE("BigInt SVO inline boundaries, checked conversions, and LLVM APInt words",
          "[bigint][svo][convert]")
{
    CHECK(BigInt{}.is_inline());
    CHECK(BigInt(42).is_inline());
    CHECK(BigInt(std::numeric_limits<std::int64_t>::min()).is_inline());
    CHECK(BigInt::from_u64(std::numeric_limits<std::uint64_t>::max()).is_inline());

    const BigInt two64 = BigInt(1) << 64U;
    CHECK_FALSE(two64.is_inline());
    CHECK(two64.limb_count() == 2);
    CHECK((two64 - BigInt(1)).is_inline());

    CHECK(BigInt(std::numeric_limits<std::int64_t>::min()).to_i64().value() ==
          std::numeric_limits<std::int64_t>::min());
    CHECK(BigInt(std::numeric_limits<std::int64_t>::max()).to_i64().value() ==
          std::numeric_limits<std::int64_t>::max());
    CHECK(two64.to_i64().error() == BigIntError::Overflow);
    CHECK(BigInt(-1).to_u64().error() == BigIntError::Overflow);
    CHECK(BigInt::from_u64(std::numeric_limits<std::uint64_t>::max())
              .to_u64()
              .value() == std::numeric_limits<std::uint64_t>::max());

    // Two's-complement round-trip for 128-bit negative integer
    const BigInt neg128 = -(BigInt(1) << 100U) - BigInt(12345);
    const auto words = neg128.to_twos_complement_words(128);
    REQUIRE(words.size() == 2);
    CHECK(BigInt::from_twos_complement_words(words, true) == neg128);
}

TEST_CASE("BigInt two's-complement bitwise ops and arithmetic shifts match Python semantics",
          "[bigint][bitwise]")
{
    CHECK((BigInt(0b1100) & BigInt(0b1010)) == 0b1000);
    CHECK((BigInt(0b1100) | BigInt(0b1010)) == 0b1110);
    CHECK((BigInt(0b1100) ^ BigInt(0b1010)) == 0b0110);
    CHECK((~BigInt(0)) == -1);
    CHECK((~BigInt(5)) == -6);
    CHECK((~BigInt(-6)) == 5);

    // Negative two's-complement bitwise ops & floor right-shift
    CHECK((BigInt(-7) >> 1U) == -4);
    CHECK((BigInt(-1) >> 100U) == -1);
    CHECK((BigInt(-5) & BigInt(3)) == 3);   // ...111011 & 011 == 011
    CHECK((BigInt(-5) | BigInt(4)) == -1);  // ...111011 | 100 == ...111111 (-1)
    CHECK((BigInt(-5) ^ BigInt(-3)) == 6);  // (-5 ^ -3) == 6
}

TEST_CASE("BigInt to_string and parse_radix round-trip accurately across all radices 2..62",
          "[bigint][radix]")
{
    const auto sample =
        BigInt::parse("-98765432109876543210987654321098765432109876543210")
            .value();
    for (int radix = 2; radix <= 62; ++radix) {
        auto text = sample.to_string(radix);
        REQUIRE(text.has_value());
        auto back = BigInt::parse_radix(*text, radix);
        REQUIRE(back.has_value());
        CHECK(*back == sample);
    }
}

TEST_CASE("BigInt Burnikel-Ziegler recursive division matches exact identity on 4000-digit operands",
          "[bigint][div][bz]")
{
    // > 50 base-2^64 limbs (> 1000 decimal digits divisor, > 2000 decimal digits dividend)
    // directly exercises Burnikel-Ziegler recursive division.
    std::string a_str = "7";
    for (int i = 0; i < 3500; ++i)
        a_str.push_back(static_cast<char>('0' + ((i * 7 + 3) % 10)));
    std::string b_str = "3";
    for (int i = 0; i < 1200; ++i)
        b_str.push_back(static_cast<char>('0' + ((i * 3 + 1) % 10)));

    const BigInt a = BigInt::parse(a_str).value();
    const BigInt b = BigInt::parse(b_str).value();
    REQUIRE(b.limb_count() >= 50);

    const auto dm = a.checked_divmod(b);
    REQUIRE(dm.has_value());
    CHECK(dm->quotient * b + dm->remainder == a);
    CHECK_FALSE(dm->remainder.is_negative());
    CHECK(dm->remainder < b);
}

TEST_CASE("BigInt number theory helpers: gcd, lcm, isqrt, ilog2/10/base, pow_mod, mod_inv",
          "[bigint][nt]")
{
    CHECK(BigInt::gcd(BigInt(48), BigInt(-18)) == 6);
    CHECK(BigInt::gcd(BigInt(0), BigInt(15)) == 15);
    CHECK(BigInt::lcm(BigInt(12), BigInt(18)) == 36);

    const BigInt big_sq = (BigInt(1) << 150U) + BigInt(12345);
    const BigInt prod = big_sq * big_sq;
    CHECK(prod.checked_isqrt().value() == big_sq);
    CHECK((prod - BigInt(1)).checked_isqrt().value() == big_sq - BigInt(1));
    CHECK(BigInt(-4).checked_isqrt().error() == BigIntError::DomainError);

    CHECK(BigInt(1).checked_ilog2().value() == 0);
    CHECK((BigInt(1) << 200U).checked_ilog2().value() == 200);
    CHECK(BigInt(0).checked_ilog2().error() == BigIntError::DomainError);

    CHECK(BigInt(999).checked_ilog10().value() == 2);
    CHECK(BigInt(1000).checked_ilog10().value() == 3);
    CHECK(BigInt(10).checked_pow(50).value().checked_ilog10().value() == 50);
    CHECK(BigInt(81).checked_ilog(BigInt(3)).value() == 4);

    // Modular exponentiation & inverse (Fermat / RSA-style)
    CHECK(BigInt(2).checked_pow_mod(BigInt(100), BigInt(1000000007)).value() ==
          976371285);
    const auto inv = BigInt(3).checked_mod_inv(BigInt(11));
    REQUIRE(inv.has_value());
    CHECK(*inv == 4); // 3 * 4 == 12 == 1 mod 11
    CHECK(BigInt(6).checked_mod_inv(BigInt(9)).error() ==
          BigIntError::DomainError);
}
