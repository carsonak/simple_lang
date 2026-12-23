/// @file
/// @brief Unknown, repeated and misspelt names.

#include "../../lib/sema/name_case.hpp"
#include "analyzed_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace slang::diag;
using namespace slang::sema_tests;

TEST_CASE("A wrong name is reported once, not again where it is sliced", "[sema][diag]") {
  CHECK(error_codes("fun f() { const s = nope[..]; }") == "S0006");
  CHECK(error_codes("fun f(n: i64) { const s = n[..]; }") == "S0013");
}

TEST_CASE("Names are declared once per scope", "[sema][diag]") {
  CHECK(error_codes("struct P { x: i64; x: i64; }") == "S0001");
  CHECK(error_codes("enum E { A, A }") == "S0001");
  CHECK(error_codes("struct P { fun m(self: *Self) {} "
                    "fun m(self: *Self) {} }") == "S0001");
  CHECK(error_codes("fun f(a: i64, a: i64) {}") == "S0001");
  CHECK(error_codes("fun f![T, T](a: T) {}") == "S0001");
  CHECK(error_codes("interface I { fun m(self: *Self, a: i64, a: i64); }") == "S0001");
  CHECK(error_codes("fun f() { const a = 1; const a = 2; }") == "S0001");
  CHECK(error_codes("enum E { P(i64, i64) } fun f(e: E) { "
                    "match e { E.P(a, a) => {} } }") == "S0001");
  CHECK(error_codes("fun f(a: i64) { const a = a + 1; { const a = a; } "
                    "const (_, _) = (1, 2); }") == "");
}

TEST_CASE("A misspelled name gets the nearest one as a hint", "[sema][diag]") {
  const auto hint_of = [](const char* src) {
    DiagnosticEngine diag;
    analyze_src(src, diag);
    REQUIRE(!diag.diagnostics().empty());
    return diag.diagnostics().front().hint;
  };
  CHECK(hint_of("fun f() -> i64 { const count = 1; return cuont; }") == "did you mean 'count'?");
  CHECK(hint_of("fun f() { prnitln(\"x\"); }") == "did you mean 'println'?");
  CHECK(hint_of("struct P { width: i64; } "
                "fun f(p: P) -> i64 { return p.widht; }") == "did you mean 'width'?");
  CHECK(hint_of("struct P { width: i64; "
                "fun area(self: *Self) -> i64 { return self.width; } } "
                "fun f(p: P) -> i64 { return p.aera(); }") == "did you mean 'area'?");
  CHECK(hint_of("struct P { width: i64; } "
                "fun f() -> P { return P.{ widht: 1 }; }") == "did you mean 'width'?");
  // Nothing near: no hint.
  CHECK(hint_of("fun f() -> i64 { const count = 1; return total; }").empty());
  // Types, variants, parameters, marks and built-in methods.
  CHECK(hint_of("struct Point { x: i64; } fun f(p: Piont) {}") == "did you mean 'Point'?");
  CHECK(hint_of("fun f(x: boool) {}") == "did you mean 'bool'?");
  CHECK(hint_of("enum E { Red, Green } fun f() -> E { return E.Gren; }") ==
        "did you mean 'Green'?");
  CHECK(hint_of("enum E { Red, Green } "
                "fun f(e: E) { match e { E.Gren => {}, _ => {} } }") == "did you mean 'Green'?");
  CHECK(hint_of("fun g(count: i64) {} fun f() { g(cuont: 1); }") == "did you mean 'count'?");
  CHECK(hint_of("@[inlinee] fun f() {}") == "did you mean 'inline'?");
  CHECK(hint_of("@[cel] struct P { x: i64; }") == "did you mean 'cell'?");
  CHECK(hint_of("fun f(s: str) -> usize { return s.lenn(); }") == "did you mean 'len'?");
  CHECK(hint_of("fun f(x: i64) { _ = x.chekced_add(1); }") == "did you mean 'checked_add'?");
  CHECK(hint_of("struct P { x: i64; fun make() -> P { return P.{ x: 1 }; } } "
                "fun f() -> P { return P.mkae(); }") == "did you mean 'make'?");
}

TEST_CASE("Names are respelled word by word", "[sema][names]") {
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
