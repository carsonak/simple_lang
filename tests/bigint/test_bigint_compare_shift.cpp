#include <catch2/catch_test_macros.hpp>

#include "slang/bigint/bigint.hpp"

using slang::BigInt;

TEST_CASE("BigInt comparisons and three-way ordering", "[bigint][compare]")
{
    const BigInt zero{};
    const auto pos1 = BigInt::parse("1000000000000000000").value();
    const auto pos2 = BigInt::parse("999999999999999999").value();
    const auto neg1 = BigInt::parse("-1000000000000000000").value();
    const auto neg2 = BigInt::parse("-999999999999999999").value();

    CHECK(zero == BigInt(0));
    CHECK(pos1 > pos2);
    CHECK(pos2 < pos1);
    CHECK(neg1 < neg2);
    CHECK(neg2 > neg1);
    CHECK(neg1 < pos2);
    CHECK(pos2 > neg1);

    CHECK(pos1 > 42);
    CHECK(neg1 < -42);
    CHECK(BigInt::parse("-123456789").value() == -123456789);
}

TEST_CASE("BigInt limb shifts preserve sign on non-zero values",
          "[bigint][shift]")
{
    const auto a = BigInt::parse("123456789").value();
    CHECK(a.shift_left_limbs(1).to_string() == "123456789000000000");

    const BigInt l2 = a.shift_left_limbs(2);
    CHECK(l2.to_string() == "123456789000000000000000000");
    CHECK(l2.shift_right_limbs(1).to_string() == "123456789000000000");
    CHECK(a.shift_right_limbs(5).is_zero());

    const BigInt neg(-42);
    const BigInt neg_l1 = neg.shift_left_limbs(1);
    CHECK(neg_l1.to_string() == "-42000000000");

    const BigInt neg_zero = neg_l1.shift_right_limbs(2);
    CHECK(neg_zero.is_zero());
    CHECK_FALSE(neg_zero.is_negative());
}
