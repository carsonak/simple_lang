#include <catch2/catch_test_macros.hpp>

#include <string>

#include "slang/bigint/bigfloat.hpp"

using slang::BigFloat;
using slang::BigIntError;
using slang::RoundingMode;

TEST_CASE("BigFloat arithmetic, parsing, and high-precision sqrt",
          "[bigint][bigfloat]")
{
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
          "[bigint][bigfloat][transcendental]")
{
    constexpr std::size_t kPrec = 256;

    // e = exp(1) = 2.718281828459045235360287471352662497757247...
    const std::string e_str = BigFloat(1, kPrec).exp().to_string(40);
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

    const BigFloat l3 =
        BigFloat(81, 160).checked_log(BigFloat(3, 160)).value();
    CHECK((l3 - BigFloat(4, 160)).abs().to_double() < 1e-40);

    // exp(ln(123.456)) == 123.456
    const auto x = BigFloat::parse("123.456", 192).value();
    const BigFloat rt = x.checked_ln().value().exp();
    CHECK((rt - x).abs().to_double() < 1e-45);

    // Domain checks
    CHECK(BigFloat(0, 128).checked_ln().error() == BigIntError::DomainError);
    CHECK(BigFloat(-5, 128).checked_ln().error() == BigIntError::DomainError);
    CHECK(BigFloat(10, 128).checked_log(BigFloat(1, 128)).error() ==
          BigIntError::DomainError);
}
