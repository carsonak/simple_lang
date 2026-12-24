/// @file
/// @brief Values in compiled programs: enums, generics, ownership, closures, and tasks.

#include "core_module.hpp"
#include "jit_support.hpp"

#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/object_emitter.hpp"
#include "slang/codegen/pass_pipeline.hpp"
#include "slang/diag/codes.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/module/slmod_io.hpp"
#include "slang/parser/parser.hpp"
#include "slang/runtime/runtime_abi.h"
#include "slang/source/source_buffer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

using namespace slang::codegen;
using namespace slang::diag;
using namespace slang::module;
using namespace slang::parser;
using namespace slang::source;

TEST_CASE("Enum payloads of any size round-trip through construction, match, ?, and repr",
          "[codegen][jit][e2e][enum]") {
  const std::string src = R"(
struct Pt { a: i64; b: i64; c: i64; }
enum Res { Ok(Pt), Err(i32) }
enum Small { Ok(i64), Err(i32) }
enum Mixed { S(str), T((i64, i64)), F(f32), Two(str, i64), Nest(Res), E }

fun mk(ok: bool) -> Res {
    if ok { return Res.Ok(Pt.{ a: 7, b: 8, c: 9 }); }
    return Res.Err(-5);
}
fun narrow(ok: bool) -> Small {
    const p = mk(ok)?; // Err must survive a change of Result layout
    return Small.Ok(p.a + p.b + p.c);
}
fun eval(m: Mixed) -> i64 {
    return match m {
        Mixed.S(s) => s.len() as i64,
        Mixed.T(t) => t.0 * 10 + t.1,
        Mixed.F(f) => (f * 2.0) as i64,
        Mixed.Two(_, n) => n,
        Mixed.Nest(r) => match r { Res.Ok(p) => p.c, Res.Err(e) => e as i64, },
        Mixed.E => 1,
    };
}
fun main() -> i64 {
    var acc: i64 = 0;
    match narrow(true) { Small.Ok(v) => { acc += v; }, Small.Err(_) => { return -1; }, }
    match narrow(false) { Small.Ok(_) => { return -2; }, Small.Err(e) => { acc += e as i64; }, }
    if acc != 19 { return -3; }
    if eval(Mixed.S("hello")) != 5 { return -4; }
    if eval(Mixed.T((4, 2))) != 42 { return -5; }
    if eval(Mixed.F(1.5)) != 3 { return -6; }
    if eval(Mixed.Two("x", 77)) != 77 { return -7; }
    if eval(Mixed.Nest(mk(true))) != 9 { return -8; }
    if eval(Mixed.E) != 1 { return -9; }
    return 0;
}
)";
  for (const OptLevel opt : {OptLevel::O0, OptLevel::O2}) {
    auto res = jit_run_i64(src, opt);
    REQUIRE(res.has_value());
    CHECK(*res == 0);
  }
}

TEST_CASE("Aggregate values cross channels, select, and Task results intact",
          "[codegen][jit][e2e][coro][timing]") {
  const std::string src = R"(
struct Pt { a: i64; b: i64; c: i64; }
fun work(n: i64) -> Pt { return Pt.{ a: n, b: n * 2, c: n * 3 }; }
fun main() -> i64 {
    const t = cor work(5);
    const p = wait t;
    if p.a + p.b + p.c != 30 { return -1; }

    const unclaimed = cor work(6); // dropped without wait: result box must not leak

    var ch: Chan![Pt] = Chan![Pt](cap: 4);
    ch <- work(1);
    ch <- work(2);
    ch <- work(3); // left queued: channel drop must free it
    const first = <-ch;
    if first.c != 3 { return -2; }
    var got: i64 = 0;
    select { const m <- ch { got = m.b; } }
    if got != 4 { return -3; }

    var names: Chan![str] = Chan![str](cap: 1);
    names <- "abcdef";
    const nm = <-names;
    return nm.len() as i64;
}
)";
  auto res = jit_run_i64(src);
  REQUIRE(res.has_value());
  CHECK(*res == 6);
}

TEST_CASE("Generic arguments are inferred for functions, methods, and constructors",
          "[codegen][jit][e2e][generics]") {
  auto res = jit_run_i64(R"(
interface Sink { fun put(self: *mut Self, n: i64) -> i64; }
struct Acc { t: i64; fun put(self: *mut Self, n: i64) -> i64 { self.t += n; return self.t; } }
struct Wrap![T: Sink] {
    w: *mut T;
    fun new(w: *mut T, start: i64 = 1) -> Self { _ = w.put(start); return Wrap![T].{ w: w }; }
    fun go![N: Numeric](self: *mut Self, n: N) -> i64 { return self.w.put(n as i64); }
    fun make(w: *mut T) -> Self { return Wrap![T].{ w: w }; }
}
fun pick![T](a: T, b: T, first: bool) -> T { if first { return a; } return b; }
fun main() -> i64 {
    var a = Acc.{ t: 0 };
    var w = Wrap(a.&mut);           // struct argument inferred, default used: t = 1
    const small: i32 = 4;
    _ = w.go(small);                // method argument inferred: t = 5
    var v = Wrap![Acc].make(a.&mut); // static method on a generic struct
    _ = v.go(5);                    // literal falls back to i64: t = 10
    const x: i32 = pick(1, small, false); // literal adopts i32
    return a.t + (x as i64);        // 14
}
)");
  REQUIRE(res.has_value());
  CHECK(*res == 14);
}

TEST_CASE("Calls with wrong arity or uninferable type arguments are rejected",
          "[codegen][e2e][diag]") {
  const auto rejects = [](const std::string& body) {
    auto res = jit_run_i64("struct S { x: i64; fun of(x: i64) -> Self { return S.{ x: x }; }\n"
                           "  fun add(self: *Self, y: i64) -> i64 { return self.x + y; } }\n"
                           "enum E { V(i64), N }\n"
                           "fun f(a: i64, b: i64 = 2) -> i64 { return a + b; }\n"
                           "fun none![T]() -> i64 { return 0; }\n"
                           "fun main() -> i64 { const s = S.of(1); " +
                           body + " return 0; }");
    return !res.has_value() && res.error() == "sema error";
  };
  CHECK_FALSE(rejects("_ = f(1); _ = s.add(2); const e = E.V(1);"));
  CHECK(rejects("_ = f();"));
  CHECK(rejects("_ = f(1, 2, 3);"));
  CHECK(rejects("_ = s.add();"));
  CHECK(rejects("_ = S.of();"));
  CHECK(rejects("const e = E.V();"));
  CHECK(rejects("const e = E.V(1, 2);"));
  CHECK(rejects("_ = none();"));
}

TEST_CASE("Owned values are destroyed exactly once on every exit path",
          "[codegen][jit][e2e][ownership]") {
  // Each destructor appends its id as a decimal digit to `log`.
  const std::string src = R"(
// Destructors note their id in a Log shared by every D. They hold its address
// as a number: a `*Log` would promise that nothing changes it meanwhile.
struct Log { v: i64; }
@[unsafe]
fun note(log: usize, id: i64) { const p = log as *mut Log; p.v = p.v * 10 + id; }
@[unsafe]
fun reset(log: usize) { const p = log as *mut Log; p.v = 0; }
struct D {
    id: i64;
    log: usize;
    fun drop(self: *mut Self) { note(self.log, self.id); }
}
struct Two { a: D; b: D; }
enum RD { Ok(D), Err(i64) }
enum RI { Ok(i64), Err(i64) }
fun mk(id: i64, log: usize) -> D { return D.{ id: id, log: log }; }
fun keep(log: usize) -> D { const a = mk(1, log); const b = mk(2, log); return a; }
fun get(ok: bool, log: usize) -> RD {
    if ok { return RD.Ok(mk(3, log)); }
    return RD.Err(0);
}
fun early(ok: bool, log: usize) -> RI {
    const a = mk(4, log);
    const t = Two.{ a: mk(5, log), b: get(ok, log)? };
    return RI.Ok(t.b.id);
}
fun maybe_drop(flag: bool, log: usize) {
    const c = mk(8, log);
    if flag { drop(move c); note(log, 9); }
}
fun with_finally(log: usize) -> i64 {
    const outer = mk(1, log);
    for var i = 2; i < 5; i += 1 {
        const inner = mk(i, log);
        if i == 3 { return 7; }
    } finally {
        note(log, 9);
    }
    return 0;
}
fun main() -> i64 {
    var log = Log.{ v: 0 };
    const l = log.&mut as usize;
    { const k = keep(l); if log.v != 2 { return -1; } }
    if log.v != 21 { return -2; }

    reset(l); _ = early(true, l);    // t.a, t.b, then a; the result is discarded
    if log.v != 534 { return -3; }
    reset(l); _ = early(false, l);   // `?` drops the finished field and `a`
    if log.v != 54 { return -4; }

    reset(l);
    { var x = mk(5, l); x = mk(6, l); if log.v != 5 { return -5; } }
    if log.v != 56 { return -6; }

    reset(l); const n = mk(7, l).id; // temporary dies with its statement
    if log.v != 7 or n != 7 { return -7; }

    reset(l);
    for var i = 1; i <= 3; i += 1 {
        const v = mk(i, l);
        if i == 1 { continue; }
        if i == 2 { break; }
    }
    if log.v != 12 { return -8; }

    reset(l);
    match get(true, l) { RD.Ok(d) => { if log.v != 0 { return -9; } }, RD.Err(_) => {}, }
    if log.v != 3 { return -10; }
    reset(l);
    {
        const r = get(true, l);
        match r { RD.Ok(d) => { if d.id != 3 { return -11; } }, RD.Err(_) => {}, }
        if log.v != 0 { return -12; }
    }
    if log.v != 3 { return -13; }

    reset(l); maybe_drop(true, l); maybe_drop(false, l);
    if log.v != 898 { return -14; }
    reset(l);
    if with_finally(l) != 7 or log.v != 2391 { return -15; }

    reset(l);
    {
        const c = mk(4, l);
        const f = fun[move c]() -> i64 { return c.id; };
        if f() + f() != 8 or log.v != 0 { return -16; }
    }
    if log.v != 4 { return -17; }
    return 0;
}
)";
  for (const OptLevel opt : {OptLevel::O0, OptLevel::O2}) {
    auto res = jit_run_i64(src, opt);
    if (!res)
      FAIL(res.error());
    CHECK(*res == 0);
  }
}

TEST_CASE("Numbers and channels copy implicitly; spawned calls run detached",
          "[codegen][jit][e2e][ownership][timing]") {
  auto res = jit_run_i64(R"(
fun bump(n: bigint) -> bigint { return n + 1; }
fun feed(ch: Chan![bigint], n: bigint) { ch <- n; }
fun main() -> i64 {
    var a: bigint = 5;
    var b = a;
    b += 10;
    const c = bump(a);
    if a != 5 or b != 15 or c != 6 { return -1; }
    const ch = Chan![bigint](cap: 2);
    feed(ch, a);
    cor feed(ch, b);
    const x = <-ch;
    const y = <-ch;
    if x + y != 20 { return -2; }
    var acc: bigint = 0;
    for v <- [a, b, c] { acc += v; }
    return (acc as i64) + (a as i64);
}
)");
  if (!res)
    FAIL(res.error());
  CHECK(*res == 31);
}

TEST_CASE("Detached tasks finish before their compiled code is freed",
          "[codegen][jit][e2e][coro][timing]") {
  for (int i = 0; i < 5; ++i) {
    const auto res = jit_run_i64(R"(
fun spin(n: i64) -> i64 {
    var acc = 0;
    for var i = 0; i < n; i += 1 { acc = (acc + i) % 1000; }
    return acc;
}
fun main() -> i64 {
    cor spin(2000000);
    cor spin(2000000);
    return 1;
}
)");
    REQUIRE(res.has_value());
    CHECK(*res == 1);
  }
}

TEST_CASE("Moves of owned values are checked", "[codegen][e2e][ownership][diag]") {
  const auto codes = [](const std::string& body) {
    const std::string src = "struct D { id: i64; fun drop(self: *mut Self) {} }\n"
                            "struct H { d: D; }\n"
                            "enum O { Some(D), None }\n"
                            "fun take(d: D) {}\n"
                            "fun main() -> i64 { " +
                            body + " return 0; }";
    SourceBuffer buf("own.sl", src);
    DiagnosticEngine diag;
    Parser p(buf, diag);
    auto parsed = p.parse_program();
    (void)analyze_with_core("own", parsed.program, diag);
    std::vector<std::string> out;
    for (const auto& d : diag.diagnostics())
      if (d.severity == slang::diag::DiagnosticSeverity::Error)
        out.emplace_back(to_string(d.code));
    return out;
  };
  using V = std::vector<std::string>;
  CHECK(codes("const a = D.{ id: 1 }; take(move a);") == V{});
  CHECK(codes("const a = D.{ id: 1 }; take(a);") == V{"S0023"});
  CHECK(codes("const a = D.{ id: 1 }; take(move a); take(move a);") == V{"S0012"});
  CHECK(codes("const a = D.{ id: 1 }; if true { take(move a); } take(move a);") == V{"S0012"});
  CHECK(codes("const a = D.{ id: 1 }; for { take(move a); }") == V{"S0012"});
  CHECK(codes("var a = D.{ id: 1 }; for { take(move a); a = D.{ id: 2 }; }") == V{});
  CHECK(codes("const h = H.{ d: D.{ id: 1 } }; take(h.d);") == V{"S0024"});
  CHECK(codes("const o = O.Some(D.{ id: 1 }); "
              "match o { O.Some(x) => { take(move x); }, O.None => {}, }") == V{"S0024"});
  CHECK(codes("const o = O.Some(D.{ id: 1 }); "
              "match move o { O.Some(x) => { take(move x); }, O.None => {}, }") == V{});
  CHECK(codes("const a: Any = D.{ id: 1 };") == V{"S0025"});
  CHECK(codes("var a = D.{ id: 1 }; a.drop();") == V{"S0026"});
  CHECK(codes("const o = O.None; match o { O.Some(3) => {}, _ => {}, }") == V{"S0027"});
}

TEST_CASE("Enum payloads with padding are sized with the target's alignment",
          "[codegen][jit][e2e][enum]") {
  // i64 aligns to 8 here but to 4 in LLVM's default layout; with the latter the payload came out
  // one word short and lost the trailing bools.
  auto res = jit_run_i64(R"(
struct M { a: u64; m: u32; t: i64; b: bool; c: bool; }
enum Res { Ok(M), Err(i64) }
fun mk(kind: i32) -> Res {
    return Res.Ok(M.{ a: 1, m: 2, t: 3, b: kind == 2, c: kind == 1 });
}
fun score(r: Res) -> i64 {
    return match r {
        Res.Ok(m) => if m.b and not m.c { yield 1; } else if m.c and not m.b { yield 2; } else { yield 9; },
        Res.Err(_) => 8,
    };
}
fun main() -> i64 { return score(mk(2)) * 10 + score(mk(1)); }
)");
  REQUIRE(res.has_value());
  CHECK(*res == 12);
}

TEST_CASE("Generic enum variants take their type arguments from the context",
          "[codegen][jit][e2e][enum]") {
  auto res = jit_run_i64(R"(
enum Opt![T] { Some(T), None }
enum Res![T, E] { Ok(T), Err(E) }
type Out = Res![i64, str];
fun half(x: i64) -> Res![i64, str] {
    if x % 2 != 0 { return Res.Err("odd"); }
    return Res.Ok(x / 2);
}
fun third(x: i64) -> Out { return Out.Ok(x / 3); }
fun get(o: Opt![i64]) -> i64 { return match o { Opt.Some(v) => v, Opt.None => 5, }; }
fun main() -> i64 {
    const none: Opt![i64] = Opt.None;
    const a = match half(8) { Res.Ok(v) => v, Res.Err(_) => 0, };
    const b = match third(9) { Res.Ok(v) => v, Res.Err(_) => 0, };
    return a * 1000 + b * 100 + get(none) * 10 + get(Opt.Some(2));
}
)");
  REQUIRE(res.has_value());
  CHECK(*res == 4352);

  CHECK_FALSE(jit_run_i64(R"(
enum Opt![T] { Some(T), None }
fun main() -> i64 { const x = Opt.None; return 0; }
)")
                  .has_value());
}

TEST_CASE("Comparison operators cover strings and NaN and reject functions",
          "[codegen][jit][e2e]") {
  auto res = jit_run_i64(R"(
fun main() -> i64 {
    var n: i64 = 0;
    const a = "abc";
    if a == "abc" and a != "abd" and a != "ab" { n += 1; }
    if a < "abd" and "ab" < a and a <= "abc" and a > "" and a >= "abc" { n += 10; }
    const zero: f64 = 0.0;
    const nan = zero / zero;
    if nan != nan and not (nan == nan) { n += 100; }
    return n;
}
)");
  REQUIRE(res.has_value());
  CHECK(*res == 111);

  for (const char* body : {"const p = fun() {}; if p == p { return 1; }",
                           R"(var s = "a"; s += "b";)", "if \"a\" == 1 { return 1; }"}) {
    auto bad = jit_run_i64(std::string("fun main() -> i64 { ") + body + " return 0; }");
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error() == "sema error");
  }
}

TEST_CASE("Addresses taken inside a region fit plain pointer parameters and fields",
          "[codegen][jit][e2e][regions]") {
  auto res = jit_run_i64(R"(
struct Ref { p: *mut i64; }
fun bump(p: *mut i64) { p.* += 1; }
fun same![T](p: T) -> T { return p; }
fun main() -> i64 {
    var n: i64 = 0;
    region {
        bump(n.&mut);
        const r = Ref.{ p: n.&mut };
        bump(r.p);
        bump(same(n.&mut));
        const tracked = n.&mut;
        bump(tracked);
        tracked.* += 1;
    }
    return n;
}
)");
  REQUIRE(res.has_value());
  CHECK(*res == 5);
}

TEST_CASE("Unknown fields and methods are diagnosed instead of crashing codegen",
          "[codegen][e2e]") {
  for (const char* expr : {"s.nope", "s.nope()", "S.nope()", "e.nope()", "n.len()"}) {
    auto res = jit_run_i64(std::string(R"(
struct S { a: i64; }
enum E { A, fun zero(self: *Self) -> i64 { return 0; } }
fun main() -> i64 {
    const s = S.{ a: 1 };
    const e = E.A;
    const n = 5;
    return )") + expr + "; }");
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error() == "sema error");
  }
  CHECK_FALSE(jit_run_i64(R"(
enum E { A, fun drop(self: *mut Self) {} }
fun main() -> i64 { return 0; }
)")
                  .has_value());
}

TEST_CASE("A labelled region takes its type from nested yields", "[codegen][e2e]") {
  auto res = jit_run_i64(R"(
fun pick(n: i64) -> i64 {
    const v = :r region {
        if n > 0 { yield :r n * 2; }
        yield :r 7;
    };
    return v;
}
fun main() -> i64 { return pick(5) * 10 + pick(0); }
)");
  REQUIRE(res.has_value());
  CHECK(*res == 107);
}

TEST_CASE("Types without a JSON form are diagnosed", "[codegen][e2e]") {
  auto res = jit_run_i64(R"(
enum E { A }
fun main() -> i64 {
    const e = E.A;
    derive_to_json(e, e);
    return 0;
}
)");
  REQUIRE_FALSE(res.has_value());
  CHECK(res.error() == "sema error");
}

TEST_CASE("match compares strings, big numbers, and booleans", "[codegen][e2e][match]") {
  const auto res = jit_run_i64(R"SLANG(
        fun word(s: str) -> i64 { return match s { "one" => 1, "two" => 2, _ => 0 }; }
        fun big(b: bigint) -> i64 {
            return match b { 100000000000000000000000 => 3, -4 => 4, _ => 0 };
        }
        fun wide(u: u64) -> i64 { return match u { 18446744073709551615 => 5, _ => 0 }; }
        fun flag(b: bool) -> i64 { return match b { true => 6, false => 7 }; }
        fun main() -> i64 {
            var n = word("two") * 10 + word("o");
            n = n * 10 + big(100000000000000000000000);
            n = n * 10 + big(-4);
            n = n * 10 + wide(18446744073709551615);
            n = n * 10 + flag(true);
            return n * 10 + flag(false);
        }
    )SLANG");
  REQUIRE(res.has_value());
  CHECK(*res == 2034567);
}

TEST_CASE("Numbers convert between widths and to arbitrary precision", "[codegen][e2e][bignum]") {
  const auto res = jit_run_i64(R"SLANG(
        fun check(ok: bool, bit: i64) -> i64 {
            return if ok { yield 0; } else { yield bit; };
        }
        fun main() -> i64 {
            var bad = 0;
            const t = true;
            bad += check(t as i64 == 1 and t as u8 == 1 and 2 as bool, 1);
            const u: u64 = 18446744073709551615;
            bad += check(u as bigint == 18446744073709551615, 2);
            bad += check((u as bigint + 1) as u64 == 0, 4);
            const w: i128 = -170141183460469231731687303715884105728;
            bad += check((w as bigint) as i128 == w, 8);
            bad += check(-2.5 as bigint == -2 and 1e20 as bigint == 100000000000000000000, 16);
            const three: bigrat = 3;
            bad += check((three / 4) as f64 == 0.75, 32);
            const half: bigfloat = 2.5;
            bad += check((half * 3) as f64 == 7.5, 64);
            // Out of range: the closest value.
            bad += check(1e300 as i64 == 9223372036854775807, 128);
            return bad;
        }
    )SLANG");
  REQUIRE(res.has_value());
  CHECK(*res == 0);
}

TEST_CASE("An array is lent as a slice", "[codegen][e2e]") {
  const auto res = jit_run_i64(R"SLANG(
        struct S { x: []i64; }
        fun second(x: []i64) -> i64 { return x[1]; }
        fun main() -> i64 {
            const a = [1, 2];
            const s = S.{ x: a[..] };
            const z: []i64 = [7, 8];
            const i: u8 = 1;
            return second(a as []i64) * 1000 + s.x[1] * 100 + second([3, 4]) * 10 + z[i];
        }
    )SLANG");
  REQUIRE(res.has_value());
  CHECK(*res == 2248);
}

TEST_CASE("Closures own their environment and may outlive their creator",
          "[codegen][e2e][closures][ownership]") {
  const auto res = jit_run_i64(R"SLANG(
        struct D { dropped: Chan![i64]; fun drop(self: *mut Self) { self.dropped <- 1; } }
        fun drops(dropped: Chan![i64]) -> i64 {
            var count = 0;
            for { match dropped.try_recv() { Some(n) => { count += n; }, None => { break; }, } }
            return count;
        }
        fun add(k: i64) -> fun(i64) -> i64 { return fun[k](x: i64) -> i64 { return x + k; }; }
        fun comp(f: fun(i64) -> i64, g: fun(i64) -> i64) -> fun(i64) -> i64 {
            return fun[f, g](x: i64) -> i64 { return g(f(x)); };
        }
        fun hold(d: D) -> fun() -> i64 { return fun[move d]() -> i64 { _ = d.dropped; return 1; }; }
        fun text(k: bigint) -> fun() -> String { return fun[k]() -> String { return f"{k}"; }; }
        fun main() -> i64 {
            const f = add(5);
            const g = add(9);
            if f(1) * 100 + g(1) != 610 { return 1; }

            var h = comp(f, g);
            for var i = 0; i < 3; i += 1 { h = comp(h, h); }
            if h(0) != 112 { return 2; }

            // The environment goes with its last copy.
            const dropped = Chan![i64](cap: 4);
            {
                const a = hold(D.{ dropped: dropped });
                { const b = a; if b() != 1 { return 3; } }
                if drops(dropped) != 0 { return 4; }
            }
            if drops(dropped) != 1 { return 5; }

            // A closure builds strings in the caller's region, or outside any.
            const s = text(100000000000000000000);
            if s() != "100000000000000000000" { return 6; }
            region r { if s() != "100000000000000000000" { return 7; } }

            const ch = Chan![fun(i64) -> i64](cap: 1);
            ch <- add(7);
            const received = <-ch;
            return received(0) * 10;
        }
    )SLANG");
  REQUIRE(res.has_value());
  CHECK(*res == 70);
}

TEST_CASE("Coroutines run function values", "[codegen][e2e][closures][coro][timing]") {
  const auto res = jit_run_i64(R"SLANG(
        fun start(b: bigint) -> Task![i64] {
            const f = fun[b](x: i64) -> i64 { return b as i64 + x; };
            return cor f(2);
        }
        fun main() -> i64 {
            const k = 4;
            const f = fun[k]() -> String { return f"k{k}"; };
            const t = cor f();
            cor f();
            const cancelled = cor f();
            if wait t != "k4" { return 1; }
            const u = start(9);
            return wait u;
        }
    )SLANG");
  REQUIRE(res.has_value());
  CHECK(*res == 11);
}

TEST_CASE("An Any outlives the function that filled it", "[codegen][e2e][any]") {
  const auto res = jit_run_i64(R"SLANG(
        fun mk(n: i64) -> Any {
            if n == 0 { return "hello"; }
            if n == 1 { return (1, 2, 3); }
            if n == 2 { return 100000000000000000000 as bigint; }
            return 5;
        }
        fun score(a: Any) -> i64 {
            return match a {
                s: str => s.len() as i64,
                t: (i64, i64, i64) => t.0 + t.1 + t.2,
                b: bigint => (b / 50000000000000000000) as i64,
                n: i64 => n,
                _ => 0,
            };
        }
        fun main() -> i64 {
            var total = 0;
            for var i = 0; i < 4; i += 1 {
                const a = mk(i);
                const b = a;
                total = total * 10 + score(b);
                if score(a) != score(b) { return -1; }
            }
            return total;
        }
    )SLANG");
  REQUIRE(res.has_value());
  CHECK(*res == 5625);
}

TEST_CASE("By-value recursive types are diagnosed instead of crashing layout",
          "[codegen][e2e][enum]") {
  auto res = jit_run_i64(R"(
struct Node { v: i64; next: Link; }
enum Link { None, Some(Node) }
fun main() -> i64 { const l = Link.None; return 0; }
)");
  REQUIRE_FALSE(res.has_value());
  CHECK(res.error() == "sema error");
}
