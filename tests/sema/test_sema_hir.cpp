#include <catch2/catch_test_macros.hpp>

#include <string>

#include "slang/diag/diagnostic.hpp"
#include "slang/hir/hir_printer.hpp"
#include "slang/parser/parser.hpp"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"

using namespace slang::diag;
using namespace slang::hir;
using namespace slang::parser;
using namespace slang::sema;
using namespace slang::source;

namespace {

HirModule analyze_src(std::string src, DiagnosticEngine& diag)
{
    SourceBuffer buf("sema_test.sl", std::move(src));
    Parser parser(buf, diag);
    auto parsed = parser.parse_program();
    SemanticAnalyzer sema(diag);
    return sema.analyze("test_mod", parsed.program);
}

} // namespace

TEST_CASE("Sema resolves untyped integers, i24/u12 bounds, and auto-promotes >i64 to bigint",
          "[sema][hir][types]")
{
    const std::string src = R"(
const SMALL = 42;
const HUGE = 100000000000000000000000000000;
const BASE62_BIG = 0zZZZZZZZZZZZZZZZZZZZZ;

fun widths() -> i24 {
    const a: i24 = -8388608;
    const b: u12 = 4095;
    const c = 123456789012345678901234567890;
    const d = 10;
    return a;
}
)";
    DiagnosticEngine diag;
    auto mod = analyze_src(src, diag);
    CHECK_FALSE(diag.has_errors());

    const std::string hir_text = format_hir(mod);
    CHECK(hir_text.find("const SMALL: i64 = 42;") != std::string::npos);
    CHECK(hir_text.find("const HUGE: bigint = 100000000000000000000000000000;") !=
          std::string::npos);
    CHECK(hir_text.find("const BASE62_BIG: bigint") != std::string::npos);

    REQUIRE(mod.functions.size() == 1);
    const auto& fn = mod.functions[0];
    CHECK(mod.types.to_string(fn.locals[0].type) == "i24");
    CHECK(mod.types.to_string(fn.locals[1].type) == "u12");
    CHECK(mod.types.to_string(fn.locals[2].type) == "bigint");
    CHECK(mod.types.to_string(fn.locals[3].type) == "i64");
    // bigint local gets an elaborated drop at block exit.
    CHECK(hir_text.find("drop %2 : bigint via slang_rt_bigint_drop;") !=
          std::string::npos);
}

TEST_CASE("Sema catches iN/uN literal overflow, const reassignment, use-after-move, and trivial drop",
          "[sema][diag]")
{
    const std::string src = R"(
fun errors() {
    const bad_u12: u12 = 4096;
    const bad_i8: i8 = 128;
    const imm = 10;
    imm = 20;
    var x = 5;
    const y = move x;
    const z = x;
    drop(move y);
}
)";
    DiagnosticEngine diag;
    (void)analyze_src(src, diag);
    CHECK(diag.has_errors());
    CHECK(diag.error_count() == 5);
}

TEST_CASE("Sema performs Pass 1 order-independent lookup, structural interfaces, and generic monomorphization",
          "[sema][hir][generics]")
{
    const std::string src = R"(
fun caller() -> i64 {
    const v = Vec2.{ x: 3, y: 4 };
    return call_metric![Vec2](v);
}

interface Metric {
    fun score(self: *Self) -> i64;
}

struct Vec2 {
    x: i64;
    y: i64;

    fun score(self: *Self) -> i64 {
        return self.x * self.x + self.y * self.y;
    }
}

fun call_metric![T: Metric](val: T) -> i64 {
    return val.score();
}
)";
    DiagnosticEngine diag;
    auto mod = analyze_src(src, diag);
    CHECK_FALSE(diag.has_errors());

    const std::string hir_text = format_hir(mod);
    CHECK(hir_text.find("fun call_metric__Vec2(") != std::string::npos);
    CHECK(hir_text.find("[mono]") != std::string::npos);
}

TEST_CASE("Sema elaborates reverse-lexical Drops, Region dominance elision, allocates, and dual $sync/$coro flags",
          "[sema][hir][regions][coro]")
{
    const std::string src = R"(
struct File {
    fd: i64;
    fun drop(self: *mut Self) {}
}

fun async_leaf(ch: Chan![i64]) -> i64 {
    return <-ch;
}

fun workflow(ch: Chan![i64]) -> i64 {
    const f1 = File.{ fd: 1 };
    const f2 = File.{ fd: 2 };
    const v = region work(capacity: 1024) {
        var n: i64 = 7;
        const ptr = n.&;
        yield ptr.*;
    };
    const t = cor async_leaf(ch);
    return v + wait t;
}
)";
    DiagnosticEngine diag;
    auto mod = analyze_src(src, diag);
    CHECK_FALSE(diag.has_errors());

    const std::string hir_text = format_hir(mod);
    CHECK(hir_text.find("fun async_leaf(") != std::string::npos);
    CHECK(hir_text.find("[dual=$sync/$coro]") != std::string::npos);
    CHECK(hir_text.find("[allocates]") != std::string::npos);
    // Dominance elides generation check inside enclosing region block.
    CHECK(hir_text.find(".*[elided]") != std::string::npos);
    // f2 drops before f1 (reverse declaration order).
    const auto pos_f2 = hir_text.find("drop %2 : File via File.drop;");
    const auto pos_f1 = hir_text.find("drop %1 : File via File.drop;");
    REQUIRE(pos_f2 != std::string::npos);
    REQUIRE(pos_f1 != std::string::npos);
    CHECK(pos_f2 < pos_f1);
}

TEST_CASE("Sema rejects uninitialized non-nullable pointers and resource handles (S0020)",
          "[sema][zero-init]")
{
    const std::string bad_ptr = R"(
        fun main() -> i64 {
            var p: *i64;
            return 0;
        }
    )";
    DiagnosticEngine d1;
    (void)analyze_src(bad_ptr, d1);
    CHECK(d1.has_errors());
    REQUIRE(!d1.diagnostics().empty());
    CHECK(d1.diagnostics().front().code == "S0020");

    const std::string bad_reg = R"(
        fun main() -> i64 {
            var r: Region;
            return 0;
        }
    )";
    DiagnosticEngine d2;
    (void)analyze_src(bad_reg, d2);
    CHECK(d2.has_errors());
    REQUIRE(!d2.diagnostics().empty());
    CHECK(d2.diagnostics().front().code == "S0020");
}
