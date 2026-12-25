#include "slang/bigint/bigrat.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

using slang::BigInt;
using slang::BigIntError;
using slang::BigRat;

TEST_CASE("BigRat maintains exact reduced fractions and exact arithmetic", "[bigint][bigrat]") {
  const auto one_third = BigRat::make(BigInt(1), BigInt(3)).value();
  const auto two_sixths = BigRat::make(BigInt(-2), BigInt(-6)).value();
  CHECK(one_third == two_sixths);
  CHECK(one_third.to_string() == "1/3");

  // Zero rounding error: (1/3) * 3 == 1 exactly!
  const BigRat exact_one = one_third * BigRat(3);
  CHECK(exact_one == BigRat(1));
  CHECK(exact_one.to_string() == "1");

  const auto dec = BigRat::parse("-1.25").value();
  CHECK(dec.to_string() == "-5/4");
  CHECK(dec.floor() == -2);
  CHECK(dec.ceil() == -1);
  CHECK(dec.trunc() == -1);

  const auto frac = BigRat::parse("2/3").value();
  CHECK((frac + one_third) == BigRat(1));
  CHECK((frac - one_third) == one_third);
  CHECK(frac.checked_div(one_third).value() == BigRat(2));
  CHECK(frac.checked_pow(-2).value().to_string() == "9/4");
  CHECK(BigRat(0).checked_pow(-1).error() == BigIntError::DivisionByZero);
  CHECK(BigRat::make(BigInt(1), BigInt(0)).error() == BigIntError::DivisionByZero);
}

TEST_CASE("BigRat remainder is what a whole number of divisors leaves", "[bigint][bigrat]") {
  const auto rat = [](std::int64_t num, std::int64_t den) {
    return BigRat::make(BigInt(num), BigInt(den)).value();
  };
  CHECK(rat(7, 2).checked_mod(rat(2, 3)).value() == rat(1, 6));
  CHECK(rat(-7, 2).checked_mod(rat(2, 3)).value() == rat(-1, 6));
  CHECK(rat(7, 2).checked_mod(rat(-2, 3)).value() == rat(1, 6));
  CHECK(rat(1, 3).checked_mod(rat(1, 2)).value() == rat(1, 3));
  CHECK(rat(3, 2).checked_mod(rat(1, 2)).value().is_zero());
  CHECK(rat(1, 2).checked_mod(BigRat{}).error() == BigIntError::DivisionByZero);
  for (std::int64_t a = -9; a <= 9; ++a) {
    for (std::int64_t b = 1; b <= 5; ++b) {
      const BigRat left = rat(a, 4);
      const BigRat right = rat(b, 3);
      const BigRat rest = left.checked_mod(right).value();
      const BigRat whole(left.checked_div(right).value().trunc());
      CHECK(whole * right + rest == left);
    }
  }
}
