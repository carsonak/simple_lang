#include <catch2/catch_test_macros.hpp>

#include <string>

#include "legacy_bi_test_helpers.hpp"

using slang_test::bi_str;
using slang_test::LegacyBiPtr;
using slang_test::make_bi;

TEST_CASE("BigInt legacy basic and signed multiplication", "[bigint][mul]")
{
    auto zero = make_bi("0");
    auto big = make_bi("123456789012345678901234567890");
    LegacyBiPtr mz(legacy_bi_mul(zero.get(), big.get()));
    CHECK(bi_str(mz) == "0");
    CHECK_FALSE(legacy_bi_is_negative(mz.get()));

    auto a = make_bi("-999999999999999999");
    auto b = make_bi("888888888888888888");
    LegacyBiPtr p1(legacy_bi_mul(a.get(), b.get()));
    CHECK(bi_str(p1) == "-888888888888888887111111111111111112");

    auto c = make_bi("-888888888888888888");
    LegacyBiPtr p2(legacy_bi_mul(a.get(), c.get()));
    CHECK(bi_str(p2) == "888888888888888887111111111111111112");

    LegacyBiPtr p_int(legacy_bi_mul_int(a.get(), -1));
    CHECK(bi_str(p_int) == "999999999999999999");
}

TEST_CASE("BigInt legacy Karatsuba large multiplication", "[bigint][mul]")
{
    // 250 digits * 250 digits -> well above KARATSUBA_GAIN_CUTOFF (21 limbs)
    std::string a_str = "1" + std::string(249, '0');
    std::string b_str = "9" + std::string(249, '0');
    auto a = make_bi(a_str.c_str());
    auto b = make_bi(b_str.c_str());
    LegacyBiPtr prod(legacy_bi_mul(a.get(), b.get()));
    CHECK(bi_str(prod) == "9" + std::string(498, '0'));

    // (10^250 - 1) * (10^250 - 1) = 10^500 - 2*10^250 + 1
    std::string nines_str(250, '9');
    auto nines = make_bi(nines_str.c_str());
    LegacyBiPtr sq(legacy_bi_mul(nines.get(), nines.get()));
    std::string expected = std::string(249, '9') + "8" + std::string(249, '0') + "1";
    CHECK(bi_str(sq) == expected);
}
