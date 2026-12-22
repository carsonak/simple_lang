#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

#include "core_module.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/hir_printer.hpp"
#include "slang/parser/parser.hpp"
#include "slang/source/source_buffer.hpp"
#include "../../lib/sema/name_case.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/module.hpp"

using namespace slang::diag;
using namespace slang::hir;
using namespace slang::parser;
using namespace slang::source;

namespace {

HirModule analyze_src(std::string src, DiagnosticEngine& diag)
{
    SourceBuffer buf("sema_test.sl", std::move(src));
    Parser parser(buf, diag);
    auto parsed = parser.parse_program();
    return analyze_with_core("test_mod", parsed.program, diag);
}

/// @brief Analyzes a program that must be rejected.
/// @return Codes of its errors in order, separated by spaces.
std::string error_codes(const std::string& src)
{
    DiagnosticEngine diag;
    (void)analyze_src(src, diag);
    std::string codes;
    for (const auto& d : diag.diagnostics())
        if (d.severity == slang::diag::DiagnosticSeverity::Error)
            codes += (codes.empty() ? "" : " ") + std::string(to_string(d.code));
    return codes;
}

/// @brief Wraps statements in a function without a return type.
std::string in_fun(const std::string& body)
{
    return "fun f() { " + body + " }";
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

    const auto found =
        std::ranges::find(mod.functions, "widths", &HirFunction::name);
    REQUIRE(found != mod.functions.end());
    const auto& fn = *found;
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
    const v = region work(cap: 1024) {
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
    CHECK(d1.diagnostics().front().code == slang::diag::Code::S0020);

    const std::string bad_reg = R"(
        fun main() -> i64 {
            var r: Task![i64];
            return 0;
        }
    )";
    DiagnosticEngine d2;
    (void)analyze_src(bad_reg, d2);
    CHECK(d2.has_errors());
    REQUIRE(!d2.diagnostics().empty());
    CHECK(d2.diagnostics().front().code == slang::diag::Code::S0020);
}

TEST_CASE("A wrong name is reported once, not again where it is sliced", "[sema][diag]")
{
    CHECK(error_codes("fun f() { const s = nope[..]; }") == "S0006");
    CHECK(error_codes("fun f(n: i64) { const s = n[..]; }") == "S0013");
}

TEST_CASE("Every way out of a function produces a value of the declared type",
          "[sema][diag][types]")
{
    CHECK(error_codes("fun f() -> i64 { }") == "S0032");
    CHECK(error_codes("fun f(a: bool) -> i64 { if a { return 1; } }") ==
          "S0032");
    CHECK(error_codes("fun f(n: i64) -> i64 { for n > 0 { return 1; } }") ==
          "S0032");
    CHECK(error_codes("fun f() -> i64 { return; }") == "S0010");
    CHECK(error_codes("fun f() -> i64 { return \"a\"; }") == "S0010");
    CHECK(error_codes("fun f() -> i64 { return true; }") == "S0010");
    CHECK(error_codes("fun f(a: i32) -> i64 { return a; }") == "S0010");
    CHECK(error_codes("fun f() -> i64 { const g = fun() -> i64 { }; return g(); }") ==
          "S0032");

    // Every one of these leaves with a value, or not at all.
    CHECK(error_codes("fun f(a: bool) -> i64 { if a { return 1; } else { return 2; } }") ==
          "");
    CHECK(error_codes("fun f(a: bool) -> i64 { match a { true => { return 1; } false => { return 2; } } }") ==
          "");
    CHECK(error_codes("fun f(a: i64) -> i64 { for { if a > 0 { return a; } } }") ==
          "");
}

TEST_CASE("Blocks used as values yield on every path", "[sema][diag][types]")
{
    CHECK(error_codes(in_fun("const a = if true { yield 1; };")) == "S0032");
    CHECK(error_codes(in_fun("const a = if true { yield 1; } else { };")) ==
          "S0032");
    CHECK(error_codes("fun f(b: bool) { const a = { if b { yield :out 1; } }; }") !=
          "");
    CHECK(error_codes(in_fun("const a = if true { yield 1; } else { yield \"a\"; };")) ==
          "S0010");
    CHECK(error_codes(in_fun("yield 1;")) == "S0011");
    // A literal takes the type of the other branches, whatever the order.
    CHECK(error_codes("fun f(b: usize) -> usize { const a = if true { yield 1; } else { yield b; }; return a; }") ==
          "");
}

TEST_CASE("A match covers every value", "[sema][diag][match]")
{
    CHECK(error_codes("fun f(a: i64) -> i64 { return match a { 1 => 2, }; }") ==
          "S0033");
    CHECK(error_codes("fun f(a: bool) -> i64 { return match a { true => 2, }; }") ==
          "S0033");
    CHECK(error_codes("enum E { A, B } fun f(a: E) -> i64 { return match a { E.A => 2, }; }") ==
          "S0033");
    CHECK(error_codes("fun f(a: i64) -> i64 { return match a { _ => 2, 1 => 3, }; }") ==
          "S0033");
    CHECK(error_codes("fun f(a: i64) -> i64 { return match a { \"a\" => 2, _ => 3, }; }") ==
          "S0027");
}

TEST_CASE("Operators, conversions, and calls reject operands of the wrong type",
          "[sema][diag][types]")
{
    CHECK(error_codes("fun f(a: i32, b: i64) -> bool { return a < b; }") ==
          "S0028");
    CHECK(error_codes("fun f(a: i32, b: i64) -> i64 { return a as i64 + b; }") ==
          "");
    CHECK(error_codes(in_fun("const a = -\"a\";")) == "S0013");
    CHECK(error_codes(in_fun("const a = not 5;")) == "S0010");
    CHECK(error_codes(in_fun("const a = ~1.5;")) == "S0013");
    CHECK(error_codes(in_fun("const a = wait 5;")) == "S0013");
    CHECK(error_codes(in_fun("const a = 5; a <- 1;")) == "S0013");
    CHECK(error_codes(in_fun("const a = 5; const b = a[0];")) == "S0013");
    CHECK(error_codes(in_fun("const a = [1]; const b = a[\"0\"];")) == "S0010");
    CHECK(error_codes(in_fun("const a = 5; for x <- a { }")) == "S0013");
    CHECK(error_codes(in_fun("const a = 5; a(1);")) == "S0013");
    CHECK(error_codes(in_fun("const a = fun(x: i64) {}; a(1, 2);")) == "S0016");
    CHECK(error_codes(in_fun("const a = \"1\" as i64;")) == "S0034");
    CHECK(error_codes("const K: i64 = \"a\";") == "S0010");
    CHECK(error_codes("struct S { v: i64; } fun f() { const s = S.{ }; }") ==
          "S0017");
    CHECK(error_codes("interface N { fun n(self: *Self) -> i64; } struct S { fun n(self: *Self) -> i64 { return 1; } } fun g(x: N) {} fun f(s: S) { g(s); }") ==
          "S0062");
    // One mistake gives one error.
    CHECK(error_codes("fun f() -> i64 { return nope(1); }") == "S0006");
    CHECK(error_codes("fun f() { const a: i64 = 1.5; }") == "S0010");
}

TEST_CASE("A reference cannot outlive its target", "[sema][diag][borrow]")
{
    CHECK(error_codes("fun f() -> *i64 { const x = 1; return x.&; }") ==
          "S0041");
    CHECK(error_codes("fun f(p: *i64) -> *i64 { return p; }") == "");
    CHECK(error_codes("fun f(s: *String) -> str { return s[..]; }") == "");
    // A variable of an inner block ends with it.
    CHECK(error_codes(in_fun("const a = 1; var p = a.&; "
                             "{ const b = 2; p = b.&; } const c = p.*;")) ==
          "S0041");
    // A temporary ends with its statement.
    CHECK(error_codes(in_fun("const v: str = f\"a{1}\" as str; const n = v.len();")) ==
          "S0041");
    CHECK(error_codes(in_fun("const s = f\"a{1}\"; const v: str = s as str; "
                             "const n = v.len();")) == "");
    // An array literal without a destructor lasts until the function returns.
    CHECK(error_codes(in_fun("const z: []i64 = [7, 8]; const n = z[1];")) == "");
    CHECK(error_codes("fun f() -> []i64 { return [7, 8]; }") == "S0041");
    // Storing a reference where it outlives its target.
    const std::string h = "struct H { p: *i64; } ";
    CHECK(error_codes(h + "fun f(h: *mut H) { const b = 2; h.p = b.&; }") ==
          "S0041");
    CHECK(error_codes(h + "fun keep(h: *mut H, p: *i64) { h.p = p; } "
                          "fun f() -> i64 { const a = 1; var h = H.{ p: a.& }; "
                          "{ const b = 2; keep(h.&mut, b.&); } return h.p.*; }") ==
          "S0041");
    // A call does not store what its signature cannot hold.
    CHECK(error_codes(h + "fun put(h: *mut H, s: str) {} "
                          "fun f(h: *mut H) { const s = f\"x{1}\"; put(h, s as str); }") ==
          "");
}

TEST_CASE("Values given to a region live as long as the region",
          "[sema][diag][borrow][regions]")
{
    CHECK(error_codes(in_fun("const x = 0; var p = x.&; "
                             "region r { p = r.alloc(5); } const y = p.*;")) ==
          "S0041");
    CHECK(error_codes(in_fun("region r { const a = r.alloc(5); "
                             "const b = r.alloc(6); const c = a.* + b.*; }")) ==
          "");
    CHECK(error_codes(in_fun("const p = Region(); const a = p.alloc(1);")) ==
          "S0039");
    // A destructor could reach a value the region already destroyed.
    CHECK(error_codes("struct D { p: *i64; fun drop(self: *mut Self) {} } "
                      "fun f() { const x = 1; region r { "
                      "const d = r.alloc(D.{ p: x.& }); } }") == "S0044");
}

TEST_CASE("A target cannot change while a reference to it is in use",
          "[sema][diag][borrow]")
{
    CHECK(error_codes(in_fun("var x = 1; const p = x.&; x = 2; "
                             "const y = p.*;")) == "S0042");
    CHECK(error_codes(in_fun("var x = 1; const p = x.&mut; const y = x; "
                             "p.* = 3;")) == "S0042");
    CHECK(error_codes(in_fun("var x = 1; const p = x.&mut; p.* = 3; "
                             "const y = x;")) == "");
    CHECK(error_codes(in_fun("var a = [1, 2, 3]; const s: []i64 = a[..]; a[0] = 5; "
                             "const y = s[0];")) == "S0042");
    // Each iteration sees what the one before changed.
    CHECK(error_codes(in_fun("var x = 1; const p = x.&; "
                             "for i <- 0..3 { const y = p.*; x = i; }")) ==
          "S0042");
    // One call cannot get a `*mut` and another reference to one variable...
    CHECK(error_codes("fun g(a: *mut i64, b: *i64) {} "
                      "fun f() { var x = 1; g(x.&mut, x.&); }") == "S0042");
    // ...but may read it while computing the other arguments.
    CHECK(error_codes("fun len(a: *i64) -> i64 { return a.*; } "
                      "fun g(a: *mut i64, n: i64) {} "
                      "fun f() { var x = 1; g(x.&mut, len(x.&)); }") == "");
    // Handing on a `*mut` ends what was derived from it.
    CHECK(error_codes("fun at(a: *mut i64) -> *i64 { return a as *i64; } "
                      "fun touch(a: *mut i64) {} "
                      "fun f(p: *mut i64) -> i64 { const q = at(p); touch(p); "
                      "return q.*; }") == "S0042");
}

TEST_CASE("Coroutines share no reference that one of them can change",
          "[sema][diag][borrow]")
{
    const std::string add = "fun add(t: *mut i64) { t.* += 1; } "
                            "fun look(t: *i64) -> i64 { return t.*; } ";
    CHECK(error_codes(add + "fun f() { var total = 0; "
                            "const a = cor add(total.&mut); "
                            "const b = cor add(total.&mut); _ = wait a; _ = wait b; }") ==
          "S0043");
    CHECK(error_codes(add + "fun f() { var total = 0; "
                            "const a = cor add(total.&mut); _ = wait a; "
                            "const b = cor add(total.&mut); _ = wait b; }") == "");
    CHECK(error_codes(add + "fun f() { var total = 0; "
                            "const a = cor look(total.&); "
                            "const b = cor look(total.&); _ = wait a; _ = wait b; }") ==
          "");
    // Nobody waits for a detached coroutine.
    CHECK(error_codes(add + "fun f() { var total = 0; cor add(total.&mut); }") ==
          "S0043");
    CHECK(error_codes("fun f(c: Chan![*i64]) { const x = 1; c <- x.&; }") ==
          "S0043");
}

TEST_CASE("Closures that refer to a local cannot outlive it",
          "[sema][diag][ownership]")
{
    const std::string d =
        "struct D { id: i64; fun drop(self: *mut Self) {} } ";
    const auto with = [&](const std::string& ret, const std::string& body) {
        return error_codes(d + "fun f(d: D)" + ret + " { " + body + " }");
    };
    const std::string refers = "fun[d.&]() -> i64 { return d.id; }";
    const std::string owns = "fun[move d]() -> i64 { return d.id; }";
    CHECK(with(" -> fun() -> i64", "return " + refers + ";") == "S0041");
    CHECK(with(" -> fun() -> i64", "const c = " + refers + "; return c;") ==
          "S0041");
    CHECK(with("", "const c = " + refers + "; cor c();") == "S0043");
    CHECK(with(" -> fun() -> i64", "return " + owns + ";") == "");
    CHECK(with(" -> i64", "const c = " + refers + "; return c();") == "");
}

TEST_CASE("Only mutable places can change", "[sema][diag][types]")
{
    const std::string s = "struct S { v: i64; } ";
    CHECK(error_codes(s + in_fun("const s = S.{ v: 1 }; s.v = 2;")) == "S0005");
    CHECK(error_codes(in_fun("const a = [1, 2]; a[0] = 2;")) == "S0005");
    CHECK(error_codes(in_fun("const a = 1; const p = a.&mut;")) == "S0005");
    CHECK(error_codes("fun f(p: *i64) { p.* = 2; }") == "S0005");
    CHECK(error_codes(in_fun("5 = 6;")) == "S0005");
    CHECK(error_codes(s + "fun f(p: *mut S) { p.v = 2; }") == "");
    CHECK(error_codes(s + in_fun("var s = S.{ v: 1 }; s.v = 2;")) == "");
}

TEST_CASE("A function without a return type gives no value", "[sema][diag][types]")
{
    CHECK(error_codes("fun h() {} fun f() { return h(); }") == "S0010");
    CHECK(error_codes("fun f() { return 5; }") == "S0010");
    CHECK(error_codes("fun h() {} fun f() { const x = h(); }") == "S0010");
    CHECK(error_codes("fun h() {} fun g![T](x: T) {} fun f() { g(h()); }") ==
          "S0010");
    CHECK(error_codes("fun f() { const x = println(\"a\"); }") == "S0010");
    CHECK(error_codes("fun f() { const g = fun[]() {}; const x = g(); }") ==
          "S0010");
    CHECK(error_codes("fun h() {} fun f(ok: bool) { if ok { return; } h(); "
                      "_ = h(); match ok { true => h(), _ => h() } return; }") ==
          "");
    CHECK(error_codes("fun id![T](x: T) -> T { return x; } "
                      "fun u() -> () { return (); } "
                      "fun f() { const a = id(()); const b = u(); }") == "");
}

TEST_CASE("'?' only returns failures of the function's own type",
          "[sema][diag][types]")
{
    const std::string decls =
        "enum R![T, E] { Ok(T), Err(E) } enum O![T] { Some(T), None } "
        "fun a() -> R![i64, str] { return R.Ok(1); } "
        "fun o() -> O![i64] { return O.Some(1); } ";
    CHECK(error_codes(decls + "fun f() -> R![i64, i32] { return R.Ok(a()?); }") ==
          "S0018");
    CHECK(error_codes(decls + "fun f() -> i64 { return a()?; }") == "S0018");
    CHECK(error_codes(decls + "fun f() -> O![i64] { return O.Some(a()?); }") ==
          "S0018");
    CHECK(error_codes(decls + "fun f() -> R![i64, str] { return R.Ok(o()?); }") ==
          "S0018");
    CHECK(error_codes(decls + "fun f() -> R![bool, str] { "
                              "return R.Ok(a()? > 0); } "
                              "fun g() -> O![bool] { return O.Some(o()? > 0); }") ==
          "");
}

TEST_CASE("A Result cannot be silently ignored", "[sema][diag]")
{
    const std::string decls = "enum R![T, E] { Ok(T), Err(E) } "
                              "fun a() -> R![i64, str] { return R.Ok(1); } ";
    CHECK(error_codes(decls + "fun f() { a(); }") == "S0037");
    CHECK(error_codes(decls + "fun f(x: bool) { match x { _ => a() } }") ==
          "S0037");
    CHECK(error_codes(decls + "fun f() { _ = a(); const r = a(); "
                              "match a() { R.Ok(_) => {} R.Err(_) => {} } }") ==
          "");
}

TEST_CASE("Names are declared once per scope", "[sema][diag]")
{
    CHECK(error_codes("struct P { x: i64; x: i64; }") == "S0001");
    CHECK(error_codes("enum E { A, A }") == "S0001");
    CHECK(error_codes("struct P { fun m(self: *Self) {} "
                      "fun m(self: *Self) {} }") == "S0001");
    CHECK(error_codes("fun f(a: i64, a: i64) {}") == "S0001");
    CHECK(error_codes("fun f![T, T](a: T) {}") == "S0001");
    CHECK(error_codes("interface I { fun m(self: *Self, a: i64, a: i64); }") ==
          "S0001");
    CHECK(error_codes("fun f() { const a = 1; const a = 2; }") == "S0001");
    CHECK(error_codes("enum E { P(i64, i64) } fun f(e: E) { "
                      "match e { E.P(a, a) => {} } }") == "S0001");
    CHECK(error_codes("fun f(a: i64) { const a = a + 1; { const a = a; } "
                      "const (_, _) = (1, 2); }") == "");
}

TEST_CASE("Generic bodies are checked where they are written",
          "[sema][diag][generics]")
{
    // Nothing calls any of these.
    CHECK(error_codes("fun f![T](x: T) -> T { return y; }") == "S0006");
    CHECK(error_codes("fun f![T](x: T) { const a: Nope = x; }") == "S0006");
    CHECK(error_codes("fun f![T](x: T, y: T) -> bool { return x > y; }") ==
          "S0028");
    CHECK(error_codes("fun f![T: Eq](x: T, y: T) -> bool { return x < y; }") ==
          "S0028");
    CHECK(error_codes("fun f![T](x: T) -> T { return x + x; }") == "S0028");
    CHECK(error_codes("fun f![T](x: T) -> i64 { return x; }") == "S0010");
    CHECK(error_codes("fun f![T](x: T) { x.go(); }") == "S0030");
    CHECK(error_codes("fun g![T: Ord](x: T) {} fun f![T](x: T) { g(x); }") ==
          "S0008");
    CHECK(error_codes("fun f![T: i64](x: T) {}") == "S0008");
    CHECK(error_codes("struct B![T] { v: T; "
                      "fun big(self: *Self) -> bool { return self.v > 0; } }") ==
          "S0028");
    CHECK(error_codes("struct B { fun f![T](self: *Self, x: T) -> T { "
                      "return x * x; } }") == "S0028");
    CHECK(error_codes("enum E![T] { V(T), fun f(self: *Self) { missing(); } }") ==
          "S0006");

    CHECK(error_codes(
              "fun top![T: Ord](x: T, y: T) -> bool { return x > y or x == y; } "
              "fun sum![T: Numeric](x: T, y: T) -> T { var s: T = 0; "
              "s += x * y - 1; return -s; } "
              "fun wide![T: Numeric](x: T) -> f64 { return x as f64; } "
              "interface Named { fun name(self: *Self) -> str; "
              "fun same(self: *Self, o: *Self) -> bool; } "
              "fun hello![T: Named](x: *T, y: *T) -> str { "
              "if x.same(y) { return x.name(); } return y.name(); } "
              "interface Source![T] { fun next(self: *mut Self) -> T; } "
              "fun pull![T, S: Source![T]](s: *mut S) -> T { return s.next(); } "
              "struct B![T] { v: T; fun get(self: *Self) -> *T { "
              "return self.v.&; } }") == "");
}

TEST_CASE("An unmet interface lists what is wrong, once", "[sema][diag]")
{
    DiagnosticEngine diag;
    analyze_src("interface Shape { fun area(self: *Self) -> i64; "
                "fun name(self: *Self) -> str; "
                "fun scale(self: *mut Self, by: i64); } "
                "struct Dot { fun name(self: *Self) -> i64 { return 1; } "
                "fun scale(self: *mut Self, by: i64) {} } "
                "fun use![T: Shape](s: *T) -> i64 { return s.area(); } "
                "fun f(d: Dot) -> i64 { return use(d.&); }",
                diag);
    REQUIRE(diag.diagnostics().size() == 1);
    const auto& d = diag.diagnostics().front();
    CHECK(d.code == slang::diag::Code::S0008);
    CHECK(d.hint.find("missing method 'area': fun() -> i64") !=
          std::string::npos);
    CHECK(d.hint.find("'name' is fun() -> i64, not fun() -> str") !=
          std::string::npos);
}

TEST_CASE("Raw memory and C functions need @[unsafe]", "[sema][diag][unsafe]")
{
    const std::string c = "extern \"C\" fun abs(x: i32) -> i32; ";
    CHECK(error_codes("fun f() { const p = 8 as *i64; }") == "S0038");
    CHECK(error_codes("fun f(a: i32) { const p = a.& as *i64; }") == "S0038");
    CHECK(error_codes("fun f(a: i32) { const p = a.& as *mut i32; }") ==
          "S0066");
    CHECK(error_codes("fun f(p: *i64) { _ = ptr_read![i64](p); }") == "S0038");
    CHECK(error_codes("fun f(s: str) { _ = str_ptr(s); }") == "S0038");
    CHECK(error_codes(c + "fun f() { _ = abs(1); }") == "S0038");
    CHECK(error_codes(c + "fun f() { const g = abs; }") == "S0038");
    CHECK(error_codes("struct B![T] { v: T; fun f(self: *Self, p: *T) { "
                      "_ = ptr_read![T](p); } }") == "S0038");
    CHECK(error_codes("fun f(a: i32) { var b = a; const p = b.&mut as *i32; "
                      "const n = p as usize; }") == "");
    CHECK(error_codes(c + "@[unsafe] fun f() -> i32 { const p = 8 as *i64; "
                          "const g = fun[]() -> i32 { return abs(1); }; "
                          "return g(); } "
                          "fun h() -> i32 { return f(); }") == "");
}

TEST_CASE("A Region is an ordinary value until a block activates it",
          "[sema][diag][regions]")
{
    const std::string r = "const r = Region(); ";
    // A stored Region holds no objects, so it moves like any owned value.
    CHECK(error_codes("fun f() -> Region { " + r + "return r; }") == "");
    CHECK(error_codes("struct S { r: Region; } "
                      "fun f() -> S { return S.{ r: Region() }; }") == "");
    CHECK(error_codes("fun f(c: Chan![Region]) { c <- Region(); }") == "");
    CHECK(error_codes("fun id![T](x: T) -> T { return x; } "
                      "fun f() { " + r + "const q = id(move r); }") == "");
    // It takes allocations only once a block activates it.
    CHECK(error_codes("fun g() {} fun f() { " + r + "g@(region: r)(); }") ==
          "S0039");
    CHECK(error_codes("fun g() {} fun f() { var p = Region(); "
                      "region r(from: p.&mut) { g@(region: r)(); } }") == "");
    CHECK(error_codes("fun f() { var p = Region(); "
                      "region r(from: p) { } }") == "S0010");
    // The active region stays in its block.
    CHECK(error_codes("fun f() { const q = region p { yield p; }; }") ==
          "S0039");
    CHECK(error_codes("fun f() -> *mut Region { region p { return p; } }") ==
          "S0039");
    CHECK(error_codes("fun f() { region p { const g = fun[move p]() {}; } }")
              .find("S0039") != std::string::npos);
    CHECK(error_codes("fun use(r: *Region) {} fun g() {} "
                      "fun f() { " + r + "use(r.&); "
                      "region s { use(s as *Region); g@(region: s)(); } }") == "");
}

TEST_CASE("A str is always UTF-8", "[sema][diag]")
{
    CHECK(error_codes(in_fun("const s = \"\\xff\";")) == "S0040");
    CHECK(error_codes(in_fun("const s = \"\\xc0\\xaf\";")) == "S0040");
    CHECK(error_codes(in_fun("const s = f\"a\\x80{1}\";")) == "S0040");
    CHECK(error_codes(in_fun("const s = \"\\xe2\\x82\\xac\\u{10FFFF}\"; "
                             "const b = b\"\\xff\";")) == "");
}

TEST_CASE("Elements can be changed only through []mut T", "[sema][diag]")
{
    const std::string decls =
        "struct P { x: i64; fun bump(self: *mut Self) { self.x += 1; } } "
        "fun fill(s: []mut i64) { s[0] = 1; } fun read(s: []i64) { } ";
    const auto codes = [&decls](const std::string& body) {
        return error_codes(decls + in_fun(body));
    };

    CHECK(codes("var a = [1, 2]; fill(a[..]); fill(a[1..]); const m = a[..]; "
                "m[1] = 3; fill(m); read(m[..]); const r: []i64 = m[..]; "
                "const e = m[0].&mut; e.* = 1; read(a[..]);") == "");
    CHECK(codes("var a = [1, 2]; const m = a[..]; read(a[..]); fill(m);") ==
          "S0042");
    CHECK(codes("fill([1, 2]);") == "");
    CHECK(codes("var ps = [P.{x: 1}]; const s = ps[..]; s[0].x = 2; "
                "s[0].bump();") == "");

    CHECK(error_codes("fun f(s: []i64) { s[0] = 1; }") == "S0005");
    CHECK(error_codes("fun f(s: []i64) { s[0] += 1; }") == "S0005");
    CHECK(error_codes("fun f(s: []i64) { const e = s[0].&mut; }") == "S0005");
    CHECK(codes("var ps = [P.{x: 1}]; const s: []P = ps[..]; s[0].x = 2;") ==
          "S0005");
    CHECK(codes("var ps = [P.{x: 1}]; const s: []P = ps[..]; s[0].bump();") ==
          "S0005");
    CHECK(codes("const a = [1, 2]; fill(a as []mut i64);") == "S0005");
    CHECK(codes("const a = [1, 2]; const s: []mut i64 = a as []mut i64;") == "S0005");
    CHECK(codes("const a = [1, 2]; fill(a[..]);") == "S0005");
    CHECK(codes("var a = [1, 2]; const r: []i64 = a[..]; fill(r);") == "S0010");
    CHECK(codes("var a = [1, 2]; const r: []i64 = a[..]; fill(r[1..]);") ==
          "S0010");
    CHECK(error_codes("fun f() { const b = b\"ab\"; b[0] = 1; }") == "S0005");
}

TEST_CASE("Module constants can be arrays", "[sema][diag]")
{
    const auto codes = [](const std::string& consts, const std::string& body) {
        return error_codes(consts + " " + in_fun(body));
    };

    CHECK(codes("const N = 2; const A: [N]u32 = [1, 2]; const B = [0 as u8; 8]; "
                "const C = [\"a\"]; const D: [0]i64 = [];",
                "const x = A[0] + 1; const s: []u32 = A[..]; var t = A; t[0] = 9; "
                "const p = A[0].&;") == "");

    CHECK(codes("const A: [2]i64 = [1];", "") == "S0010");
    CHECK(codes("const A: i64 = [1];", "") == "S0010");
    CHECK(codes("const A = [1, \"a\"];", "") == "S0010");
    CHECK(codes("const A: [2]u8 = [1, 300];", "") == "S0004");
    CHECK(codes("const A = [];", "") == "S0010");
    CHECK(codes("const A = [b\"a\"];", "") == "S0003");
    CHECK(codes("const A = [1]; const B = A;", "") == "S0003");
    CHECK(codes("const S = \"\\xff\";", "") == "S0040");
    CHECK(codes("const S = [\"\\xff\"];", "") == "S0040");

    CHECK(codes("const A = [1, 2];", "A[0] = 3;") == "S0005");
    CHECK(codes("const A = [1, 2];", "const p = A.&mut;") == "S0005");
    CHECK(codes("const A = [1, 2];", "const s: []mut i64 = A as []mut i64;") == "S0005");
    CHECK(codes("const A = [1, 2];", "const s: []mut i64 = A[..];") ==
          "S0005");
    CHECK(codes("const N = 3;", "const p = N.&mut;") == "S0005");
}

TEST_CASE("A String changes only where it may, and moves like other values",
          "[sema][diag][string]")
{
    CHECK(error_codes("fun take(s: str) {} "
                      "fun f(p: *mut String) { var s = String(\"a\"); "
                      "s.push_str(\"b\"); p.push_char('c'); take(s as str); take(p.*[..]); "
                      "const same = s == \"ab\"; s.clear(); }") == "");
    CHECK(error_codes(in_fun("const s = String(); s.push_str(\"a\");")) ==
          "S0005");
    CHECK(error_codes("fun f(s: *String) { s.clear(); }") == "S0010");
    CHECK(error_codes(in_fun("const a = String(); const b = a;")) == "S0023");
    CHECK(error_codes(in_fun("const a = String(); const n: i64 = move a;")) ==
          "S0010");
}

TEST_CASE("A misspelled name gets the nearest one as a hint", "[sema][diag]")
{
    const auto hint_of = [](const char* src) {
        DiagnosticEngine diag;
        analyze_src(src, diag);
        REQUIRE(!diag.diagnostics().empty());
        return diag.diagnostics().front().hint;
    };
    CHECK(hint_of("fun f() -> i64 { const count = 1; return cuont; }") ==
          "did you mean 'count'?");
    CHECK(hint_of("fun f() { prnitln(\"x\"); }") == "did you mean 'println'?");
    CHECK(hint_of("struct P { width: i64; } "
                  "fun f(p: P) -> i64 { return p.widht; }") ==
          "did you mean 'width'?");
    CHECK(hint_of("struct P { width: i64; "
                  "fun area(self: *Self) -> i64 { return self.width; } } "
                  "fun f(p: P) -> i64 { return p.aera(); }") ==
          "did you mean 'area'?");
    CHECK(hint_of("struct P { width: i64; } "
                  "fun f() -> P { return P.{ widht: 1 }; }") ==
          "did you mean 'width'?");
    // Nothing near: no hint.
    CHECK(hint_of("fun f() -> i64 { const count = 1; return total; }").empty());
    // Types, variants, parameters, marks and built-in methods.
    CHECK(hint_of("struct Point { x: i64; } fun f(p: Piont) {}") ==
          "did you mean 'Point'?");
    CHECK(hint_of("fun f(x: boool) {}") == "did you mean 'bool'?");
    CHECK(hint_of("enum E { Red, Green } fun f() -> E { return E.Gren; }") ==
          "did you mean 'Green'?");
    CHECK(hint_of("enum E { Red, Green } "
                  "fun f(e: E) { match e { E.Gren => {}, _ => {} } }") ==
          "did you mean 'Green'?");
    CHECK(hint_of("fun g(count: i64) {} fun f() { g(cuont: 1); }") ==
          "did you mean 'count'?");
    CHECK(hint_of("@[inlinee] fun f() {}") == "did you mean 'inline'?");
    CHECK(hint_of("@[cel] struct P { x: i64; }") == "did you mean 'cell'?");
    CHECK(hint_of("fun f(s: str) -> usize { return s.lenn(); }") ==
          "did you mean 'len'?");
    CHECK(hint_of("fun f(x: i64) { _ = x.chekced_add(1); }") ==
          "did you mean 'checked_add'?");
    CHECK(hint_of("struct P { x: i64; fun make() -> P { return P.{ x: 1 }; } } "
                  "fun f() -> P { return P.mkae(); }") == "did you mean 'make'?");
}

TEST_CASE("Names are respelled word by word", "[sema][names]")
{
    using slang::sema::NameCase;
    using slang::sema::respell;
    CHECK(respell("JSONValue", NameCase::Pascal) == "JsonValue");
    CHECK(respell("json_value", NameCase::Pascal) == "JsonValue");
    CHECK(respell("userName", NameCase::Snake) == "user_name");
    CHECK(respell("utf8_valid", NameCase::Snake) == "utf8_valid");
    CHECK(respell("maxDepth", NameCase::UpperSnake) == "MAX_DEPTH");
    CHECK(respell("_Unused", NameCase::Snake) == "_unused");
    CHECK(respell("type_", NameCase::Snake) == "type_");
    CHECK(respell("T", NameCase::Pascal) == "T");
}

TEST_CASE("Sema marks suspending functions accurately across select, indirect, interface, yield, and spawn",
          "[sema][hir][coroutines]")
{
    const std::string src = R"(
interface Job { fun run(self: *Self) -> i64; }
struct Worker {
    v: i64;
    fun run(self: *Self) -> i64 {
        yield;
        return self.v;
    }
}

fun plain(x: i64) -> i64 { return x + 1; }
fun yielder() { yield; }
fun selector(ch: Chan![i64]) { select { const v <- ch { _ = v; } _ { } } }
fun indirect(f: fun(i64) -> i64) -> i64 { return f(1); }
fun via_iface(j: *Job) -> i64 { return j.run(); }
fun just_convert(w: *Worker) -> *Job { return w as *Job; }
fun spawner() -> Task![i64] { return cor plain(1); }
fun spawner_of_suspending() -> Task![()] { return cor yielder(); }
fun canceller() { const t = cor plain(1); t.cancel(); }
fun calls_yielder() { yielder(); }
)";
    DiagnosticEngine diag;
    const HirModule mod = analyze_src(src, diag);
    for (const auto& d : diag.diagnostics()) {
        UNSCOPED_INFO(d.message);
    }
    CHECK_FALSE(diag.has_errors());
    const auto is_susp = [&](std::string_view name) {
        const auto it = std::ranges::find(mod.functions, name, &HirFunction::name);
        REQUIRE(it != mod.functions.end());
        return it->is_suspending;
    };
    CHECK_FALSE(is_susp("plain"));
    CHECK(is_susp("yielder"));
    CHECK(is_susp("selector"));
    CHECK(is_susp("indirect"));
    CHECK(is_susp("via_iface"));
    CHECK_FALSE(is_susp("just_convert"));
    CHECK_FALSE(is_susp("spawner"));
    CHECK_FALSE(is_susp("spawner_of_suspending"));
    CHECK(is_susp("canceller"));
    CHECK(is_susp("calls_yielder"));

    const std::string printed = format_hir(mod);
    CHECK(printed.contains("fun yielder() -> () [dual=$sync/$coro]"));
    CHECK(printed.contains("fun selector("));
    CHECK(printed.contains("fun via_iface("));
    CHECK_FALSE(printed.contains("fun just_convert(w: *Worker) -> *Job [dual=$sync/$coro]"));
    CHECK_FALSE(printed.contains("fun spawner_of_suspending() -> Task![()] [dual=$sync/$coro]"));
}
