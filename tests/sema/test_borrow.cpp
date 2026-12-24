/// @file
/// @brief References do not outlive what they refer to, and nothing changes behind them.

#include "analyzed_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace slang::sema_tests;

TEST_CASE("A reference cannot outlive its target", "[sema][diag][borrow]") {
  CHECK(error_codes("fun f() -> *i64 { const x = 1; return x.&; }") == "S0041");
  CHECK(error_codes("fun f(p: *i64) -> *i64 { return p; }") == "");
  CHECK(error_codes("fun f(s: *String) -> str { return s[..]; }") == "");
  // A variable of an inner block ends with it.
  CHECK(error_codes(in_fun("const a = 1; var p = a.&; "
                           "{ const b = 2; p = b.&; } const c = p.*;")) == "S0041");
  // A temporary ends with its statement.
  CHECK(error_codes(in_fun("const v: str = f\"a{1}\" as str; const n = v.len();")) == "S0041");
  CHECK(error_codes(in_fun("const s = f\"a{1}\"; const v: str = s as str; "
                           "const n = v.len();")) == "");
  // An array literal without a destructor lasts until the function returns.
  CHECK(error_codes(in_fun("const z: []i64 = [7, 8]; const n = z[1];")) == "");
  CHECK(error_codes("fun f() -> []i64 { return [7, 8]; }") == "S0041");
  // Storing a reference where it outlives its target.
  const std::string h = "struct H { p: *i64; } ";
  CHECK(error_codes(h + "fun f(h: *mut H) { const b = 2; h.p = b.&; }") == "S0041");
  CHECK(error_codes(h + "fun keep(h: *mut H, p: *i64) { h.p = p; } "
                        "fun f() -> i64 { const a = 1; var h = H.{ p: a.& }; "
                        "{ const b = 2; keep(h.&mut, b.&); } return h.p.*; }") == "S0041");
  // A call does not store what its signature cannot hold.
  CHECK(error_codes(h + "fun put(h: *mut H, s: str) {} "
                        "fun f(h: *mut H) { const s = f\"x{1}\"; put(h, s as str); }") == "");
}

TEST_CASE("Values given to a region live as long as the region", "[sema][diag][borrow][regions]") {
  CHECK(error_codes(in_fun("const x = 0; var p = x.&; "
                           "region r { p = r.alloc(5); } const y = p.*;")) == "S0041");
  CHECK(error_codes(in_fun("region r { const a = r.alloc(5); "
                           "const b = r.alloc(6); const c = a.* + b.*; }")) == "");
  CHECK(error_codes(in_fun("const p = Region(); const a = p.alloc(1);")) == "S0039");
  // A destructor could reach a value the region already destroyed.
  CHECK(error_codes("struct D { p: *i64; fun drop(self: *mut Self) {} } "
                    "fun f() { const x = 1; region r { "
                    "const d = r.alloc(D.{ p: x.& }); } }") == "S0044");
}

TEST_CASE("A target cannot change while a reference to it is in use", "[sema][diag][borrow]") {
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
                           "for i <- 0..3 { const y = p.*; x = i; }")) == "S0042");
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

TEST_CASE("A destructor uses the references of its value", "[sema][diag][borrow]") {
  const std::string d = "struct D { p: *i64; fun drop(self: *mut Self) { _ = self.p.*; } } "
                        "struct Plain { p: *i64; } ";
  const auto body = [&](const std::string& code) {
    return error_codes(d + in_fun(code));
  };
  // Variables end in the opposite order of their declarations.
  CHECK(body("const x = 1; const _d = D.{ p: x.& };") == "");
  CHECK(body("const a = 0; var d = D.{ p: a.& }; const x = 1; d.p = x.&;") == "S0041");
  CHECK(body("const a = 0; var d = Plain.{ p: a.& }; const x = 1; d.p = x.&;") == "");
  // Changed before its end, and after it.
  CHECK(body("var x = 1; const _d = D.{ p: x.& }; x = 2;") == "S0042");
  CHECK(body("var x = 1; { const _d = D.{ p: x.& }; } x = 2;") == "");
  CHECK(body("var x = 1; const d = D.{ p: x.& }; drop(move d); x = 2;") == "");
  // Moved to a caller or into another value, it goes on using them.
  CHECK(body("var x = 1; const d = D.{ p: x.& }; const _e = (move d, 1); x = 2;") == "S0042");
  CHECK(error_codes(d + "fun f(p: *i64) -> D { const d = D.{ p: p }; return d; }") == "");
  // Also when a jump leaves the block.
  CHECK(body("const a = 0; for i <- 0..2 { var d = D.{ p: a.& }; const x = i; d.p = x.&; "
             "if i == 1 { break; } }") == "S0041");
}

TEST_CASE("What follows an endless loop is not checked", "[sema][diag][borrow]") {
  CHECK(error_codes("struct D { id: i64; fun drop(self: *mut Self) {} } "
                    "fun f() -> i64 { const a = D.{ id: 1 }; for { println(a.id); } return 0; }") ==
        "");
}

TEST_CASE("Parts behind a pointer are told apart by their fields", "[sema][diag][borrow]") {
  const std::string s = "struct In { n: i64; m: i64; } struct S { a: In; b: In; } "
                        "fun set(p: *mut i64) { p.* = 1; } fun set_all(s: *mut S) {} ";
  const auto body = [&](const std::string& code) {
    return error_codes(s + "fun f(s: *mut S) { " + code + " }");
  };
  CHECK(body("const p = s.a.n.&; s.b.n = 2; _ = p.*;") == "");
  CHECK(body("const p = s.a.n.&; s.a.m = 2; _ = p.*;") == "");
  CHECK(body("const p = s.a.n.&; set(s.a.m.&mut); _ = p.*;") == "");
  CHECK(body("const p = s.a.n.&; set(s.a.n.&mut); _ = p.*;") == "S0042");
  CHECK(body("const p = s.a.n.&; set_all(s); _ = p.*;") == "S0042");
  CHECK(body("const p = s.a.&; set(s.a.n.&mut); _ = p.n;") == "S0042");
  // A `*mut` that was lent on is not used in between.
  CHECK(body("const p = s.a.&mut; set(p.n.&mut); p.m = 3;") == "");
  CHECK(body("const p = s.a.n.&mut; s.a.n = 3; p.* = 2;") == "S0042");
}

TEST_CASE("Coroutines share no reference that one of them can change", "[sema][diag][borrow]") {
  const std::string add = "fun add(t: *mut i64) { t.* += 1; } "
                          "fun look(t: *i64) -> i64 { return t.*; } ";
  CHECK(error_codes(add + "fun f() { var total = 0; "
                          "const a = cor add(total.&mut); "
                          "const b = cor add(total.&mut); _ = wait a; _ = wait b; }") == "S0043");
  CHECK(error_codes(add + "fun f() { var total = 0; "
                          "const a = cor add(total.&mut); _ = wait a; "
                          "const b = cor add(total.&mut); _ = wait b; }") == "");
  CHECK(error_codes(add + "fun f() { var total = 0; "
                          "const a = cor look(total.&); "
                          "const b = cor look(total.&); _ = wait a; _ = wait b; }") == "");
  // Nobody waits for a detached coroutine.
  CHECK(error_codes(add + "fun f() { var total = 0; cor add(total.&mut); }") == "S0043");
  CHECK(error_codes("fun f(c: Chan![*i64]) { const x = 1; c <- x.&; }") == "S0043");
}

TEST_CASE("Closures that refer to a local cannot outlive it", "[sema][diag][ownership]") {
  const std::string d = "struct D { id: i64; fun drop(self: *mut Self) {} } ";
  const auto with = [&](const std::string& ret, const std::string& body) {
    return error_codes(d + "fun f(d: D)" + ret + " { " + body + " }");
  };
  const std::string refers = "fun[d.&]() -> i64 { return d.id; }";
  const std::string owns = "fun[move d]() -> i64 { return d.id; }";
  CHECK(with(" -> fun() -> i64", "return " + refers + ";") == "S0041");
  CHECK(with(" -> fun() -> i64", "const c = " + refers + "; return c;") == "S0041");
  CHECK(with("", "const c = " + refers + "; cor c();") == "S0043");
  CHECK(with(" -> fun() -> i64", "return " + owns + ";") == "");
  CHECK(with(" -> i64", "const c = " + refers + "; return c();") == "");
}
