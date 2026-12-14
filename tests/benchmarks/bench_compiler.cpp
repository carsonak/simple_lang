#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/catch_test_macros.hpp>

#include <string>

#include "slang/bigint/bigfloat.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/source/source_buffer.hpp"

using slang::BigInt;
using slang::diag::DiagnosticEngine;
using slang::lexer::Lexer;
using slang::source::SourceBuffer;

TEST_CASE("BigInt micro-benchmarks", "[!benchmark][bigint]")
{
    const std::string dec_1k = "6" + std::string(999, '7');
    const std::string hex_1k = "0x" + std::string(800, 'F');
    const std::string b62_500 = "0z" + std::string(500, 'z');

    const BigInt a = BigInt::parse("9" + std::string(999, '8')).value();
    const BigInt b = BigInt::parse("7" + std::string(999, '3')).value();
    const BigInt dividend = BigInt::parse("8" + std::string(1999, '5')).value();
    const BigInt divisor = BigInt::parse("3" + std::string(999, '4')).value();

    BENCHMARK("BigInt::parse decimal (1000 digits)")
    {
        return BigInt::parse(dec_1k).has_value();
    };

    BENCHMARK("BigInt::parse hex 0x (800 hex digits)")
    {
        return BigInt::parse(hex_1k).has_value();
    };

    BENCHMARK("BigInt::parse base62 0z (500 digits)")
    {
        return BigInt::parse(b62_500).has_value();
    };

    BENCHMARK("BigInt Karatsuba multiply (1000 x 1000 digits)")
    {
        return (a * b).limb_count();
    };

    BENCHMARK("BigInt Knuth/BZ divmod (2000 / 1000 digits)")
    {
        return dividend.checked_divmod(divisor).value().quotient.limb_count();
    };

    const slang::BigFloat bf2(2, 256);
    BENCHMARK("BigFloat::checked_ln(2) at 256-bit precision")
    {
        return bf2.checked_ln().value().precision();
    };
}

TEST_CASE("Lexer throughput micro-benchmark", "[!benchmark][lexer]")
{
    std::string source;
    source.reserve(256 * 1024);
    for (int i = 0; i < 4000; ++i) {
        source +=
            "fun step(x: i64) -> str { // iteration comment\n"
            "  for k <- items { if k != 0xFF and k > 0z1A { return f\"val={k ** 2:x}\"; } }\n"
            "  return \"ok\\n\";\n"
            "}\n";
    }
    const SourceBuffer buffer("bench.sl", std::move(source));

    BENCHMARK("Lexer tokenize_all (~220 KB, logging off)")
    {
        DiagnosticEngine diag;
        Lexer lexer(buffer, diag, nullptr);
        return lexer.tokenize_all().size();
    };
}
