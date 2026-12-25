#include "slang/bigint/bigfloat.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

using slang::BigFloat;
using slang::BigInt;
using slang::BigIntError;

TEST_CASE("BigFloat arithmetic, parsing, and high-precision sqrt", "[bigint][bigfloat]") {
  const auto a = BigFloat::parse("1.5", 128).value();
  const auto b = BigFloat::parse("0.25", 128).value();
  CHECK((a + b).to_string(10) == "1.75");
  CHECK((a + b).to_fixed(0) == "2");
  CHECK((a + b).to_fixed(4) == "1.7500");
  // Half-way goes to the even digit, as for `double`.
  CHECK(b.to_fixed(1) == "0.2");
  CHECK((-b).to_fixed(3) == "-0.250");
  CHECK((a - b).to_string(10) == "1.25");
  CHECK((a * b).to_string(10) == "0.375");
  CHECK(a.checked_div(b).value().to_string(10) == "6");
  CHECK(a.checked_div(BigFloat(0, 128)).error() == BigIntError::DivisionByZero);

  // sqrt(2) to 45 decimal digits at 256-bit precision
  const BigFloat two(2, 256);
  const std::string s2 = two.checked_sqrt().value().to_string(45);
  CHECK(s2.starts_with("1.4142135623730950488016887242096980785696718"));
  CHECK(BigFloat(-1, 128).checked_sqrt().error() == BigIntError::DomainError);
}

TEST_CASE("BigFloat computes high-precision exp, ln, log2, log10, and arbitrary-base log",
          "[bigint][bigfloat][transcendental]") {
  constexpr std::size_t kPrec = 256;

  // e = exp(1) = 2.718281828459045235360287471352662497757247...
  const std::string e_str = BigFloat(1, kPrec).checked_exp().value().to_string(40);
  CHECK(e_str.starts_with("2.71828182845904523536028747135266249775"));

  // ln(2) = 0.6931471805599453094172321214581765680755...
  const std::string ln2_str = BigFloat(2, kPrec).checked_ln().value().to_string(40);
  CHECK(ln2_str.starts_with("0.69314718055994530941723212145817656807"));

  // ln(10) = 2.3025850929940456840179914546843642076011...
  const std::string ln10_str = BigFloat(10, kPrec).checked_ln().value().to_string(40);
  CHECK(ln10_str.starts_with("2.3025850929940456840179914546843642076"));

  // log2(1024) == 10, log10(1000) == 3, log_3(81) == 4
  const BigFloat l2 = BigFloat(1024, 160).checked_log2().value();
  CHECK((l2 - BigFloat(10, 160)).abs().to_double() < 1e-40);

  const BigFloat l10 = BigFloat(1000, 160).checked_log10().value();
  CHECK((l10 - BigFloat(3, 160)).abs().to_double() < 1e-40);

  const BigFloat l3 = BigFloat(81, 160).checked_log(BigFloat(3, 160)).value();
  CHECK((l3 - BigFloat(4, 160)).abs().to_double() < 1e-40);

  // exp(ln(123.456)) == 123.456
  const auto x = BigFloat::parse("123.456", 192).value();
  const BigFloat rt = x.checked_ln().value().checked_exp().value();
  CHECK((rt - x).abs().to_double() < 1e-45);

  // Domain checks
  CHECK(BigFloat(0, 128).checked_ln().error() == BigIntError::DomainError);
  CHECK(BigFloat(-5, 128).checked_ln().error() == BigIntError::DomainError);
  CHECK(BigFloat(10, 128).checked_log(BigFloat(1, 128)).error() == BigIntError::DomainError);
}

TEST_CASE("BigFloat rounds its last decimal digit", "[bigint][bigfloat]") {
  const BigFloat third = BigFloat(35, 128).checked_div(BigFloat(3, 128)).value();
  CHECK(third.to_string(5) == "11.667");
  CHECK(BigFloat::parse("99.996", 128).value().to_string(4) == "100");
  CHECK(BigFloat::parse("99.94", 128).value().to_string(3) == "99.9");
  // The root of this number goes on behind the bits that are kept.
  const BigFloat below(BigFloat::from_mantissa_exp(slang::BigInt(0xffff), 0, 16));
  CHECK(below.checked_sqrt().value().to_string(5) == "256");
}

// The expected numbers are from Python's `decimal`, with 70 digits.

TEST_CASE("BigFloat keeps its digits close to 1 and far from it", "[bigint][bigfloat]") {
  const auto power_of_two = [](std::int64_t exponent) {
    return BigFloat::from_mantissa_exp(slang::BigInt(1), exponent, 200);
  };
  const auto ln_of = [](const BigFloat& x) {
    return x.checked_ln().value().to_string(50);
  };
  const BigFloat one(1, 200);
  CHECK(ln_of(one) == "0");
  CHECK(ln_of(one - power_of_two(-150)) ==
        "-7.0064923216240853546186479164495806564013097118371e-46");
  CHECK(ln_of(one + power_of_two(-150)) ==
        "7.006492321624085354618647916449580656401309706928e-46");
  CHECK(ln_of(BigFloat::parse("0.75", 200).value()) ==
        "-0.28768207245178092743921900599382743150350971089776");
  CHECK(ln_of(BigFloat::parse("1.5", 200).value()) ==
        "0.40546510810816438197801311546434913657199042346249");
  CHECK(ln_of(BigFloat(123456789, 200)) == "18.63140176616801803319393334796320420971368184102");
  CHECK(ln_of(power_of_two(-1000)) == "-693.14718055994530941723212145817656807550013436026");

  const auto exp_of = [](const char* text) {
    return BigFloat::parse(text, 200).value().checked_exp().value().to_string(50);
  };
  CHECK(exp_of("-1") == "0.36787944117144232159552377016146086744581113103177");
  CHECK(exp_of("0.5") == "1.6487212707001281468486507878141635716537761007101");
  CHECK(exp_of("1000") == "1.9700711140170469938888793522433231253169379853238e+434");
  CHECK(exp_of("-1000") == "5.0759588975494567652918094795743369193055992828928e-435");
  CHECK(exp_of("1000000000") == "8.0029817706609725330419093743650006887823149971764e+434294481");
  CHECK(exp_of("-1000000000") == "1.2495342719210132809243784990149910897645113791867e-434294482");
  CHECK(power_of_two(100).checked_exp().error() == BigIntError::Overflow);
  CHECK((-power_of_two(100)).checked_exp().value().is_zero());
}

TEST_CASE("BigFloat shows very large and very small numbers quickly", "[bigint][bigfloat]") {
  const auto text_of = [](std::int64_t mantissa, std::int64_t exponent) {
    return BigFloat::from_mantissa_exp(slang::BigInt(mantissa), exponent, 128).to_string(38);
  };
  CHECK(text_of(1, 2147483647) == "8.8080652584198167660374657489592014283e+646456992");
  CHECK(text_of(1, -1073741824) == "2.3825649048879510732161697817326745204e-323228497");
  CHECK(text_of(3, 60000) == "1.8917384610053470071780078473770922849e+18062");
  CHECK(BigFloat::from_mantissa_exp(slang::BigInt(1), -1073741824, 128).to_fixed(3) == "0.000");
}

TEST_CASE("BigFloat remainder is exact", "[bigint][bigfloat]") {
  const auto whole = [](std::int64_t value) {
    return BigFloat(value);
  };

  // The same as fmod(), which is exact too.
  const std::vector<double> numbers{7.5, -7.5, 2.0, 0.1, 1e300, 1e-300, 3.0, 1.0 / 3.0, 5e-324};
  for (const double a : numbers) {
    for (const double b : numbers) {
      INFO(a << " % " << b);
      const auto rest = BigFloat::from_double(a).checked_mod(BigFloat::from_double(b)).value();
      CHECK(rest == BigFloat::from_double(std::fmod(a, b)));
    }
  }
  CHECK(whole(0).checked_mod(whole(3)).value().is_zero());
  CHECK(whole(3).checked_mod(whole(0)).error() == BigIntError::DivisionByZero);
  // Far apart: 2 ** 1000000000 leaves 2 of 7, since 2 ** 3 leaves 1.
  const auto huge = BigFloat::from_mantissa_exp(BigInt(1), 1'000'000'000);
  CHECK(huge.checked_mod(whole(7)).value() == whole(2));
  CHECK(whole(7).checked_mod(huge).value() == whole(7));
}
