#include <cerrno>
#include <catch2/catch_test_macros.hpp>

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/object_emitter.hpp"
#include "slang/codegen/pass_pipeline.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/module/slmod_io.hpp"
#include "slang/parser/parser.hpp"
#include "slang/runtime/runtime_abi.h"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"

using namespace slang::codegen;
using namespace slang::diag;
using namespace slang::module;
using namespace slang::parser;
using namespace slang::sema;
using namespace slang::source;

namespace {

std::expected<std::int64_t, std::string>
jit_run_i64(std::string src, OptLevel opt = OptLevel::O0)
{
    SourceBuffer buf("e2e.sl", std::move(src));
    DiagnosticEngine diag;
    Parser p(buf, diag);
    auto parsed = p.parse_program();
    if (diag.has_errors())
        return std::unexpected(std::string("parse error"));

    SemanticAnalyzer sema(diag);
    auto hir_mod = sema.analyze("e2e", parsed.program);
    if (diag.has_errors())
        return std::unexpected(std::string("sema error"));

    LlvmBackendContext backend;
    auto llvm_mod = emit_llvm_ir(backend, hir_mod);
    if (!llvm_mod)
        return std::unexpected(llvm_mod.error());
    if (auto pr = run_optimization_pipeline(**llvm_mod, opt); !pr)
        return std::unexpected(pr.error());

    auto jit = JitEngine::create();
    if (!jit)
        return std::unexpected(jit.error());
    if (auto ar = (*jit)->add_module(std::move(*llvm_mod), backend.take_context());
        !ar) {
        return std::unexpected(ar.error());
    }
    return (*jit)->run_i64("main");
}

std::expected<std::string, std::string> jit_run_str(std::string src)
{
    SourceBuffer buf("e2e_str.sl", std::move(src));
    DiagnosticEngine diag;
    Parser p(buf, diag);
    auto parsed = p.parse_program();
    if (diag.has_errors())
        return std::unexpected(std::string("parse error"));

    SemanticAnalyzer sema(diag);
    auto hir_mod = sema.analyze("e2e_str", parsed.program);
    if (diag.has_errors())
        return std::unexpected(std::string("sema error"));

    LlvmBackendContext backend;
    auto llvm_mod = emit_llvm_ir(backend, hir_mod);
    if (!llvm_mod)
        return std::unexpected(llvm_mod.error());
    if (auto pr = run_optimization_pipeline(**llvm_mod, OptLevel::O1); !pr)
        return std::unexpected(pr.error());

    auto jit = JitEngine::create();
    if (!jit)
        return std::unexpected(jit.error());
    if (auto ar = (*jit)->add_module(std::move(*llvm_mod), backend.take_context());
        !ar) {
        return std::unexpected(ar.error());
    }
    return (*jit)->run_str("main");
}

std::atomic<int> g_stale_traps{0};

void test_trap_cb(const char* /*code*/, const char* /*msg*/)
{
    g_stale_traps.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

TEST_CASE("E2E JIT executes i24/i64 math, **, if-yield, for <-, then/finally, structs, enums, and generics",
          "[codegen][jit][e2e]")
{
    const std::string src = R"(
struct Vec2 {
    x: i64;
    y: i64;
    fun norm_sq(self: *Self) -> i64 {
        return self.x * self.x + self.y * self.y;
    }
}

enum ResultTag {
    Ok(i64),
    Err(i64),
}

fun double_val![T: Numeric](x: T) -> T {
    return x + x;
}

fun main() -> i64 {
    const v = Vec2.{ x: 3, y: 4 };
    var total = v.norm_sq(); // 25
    const arr = [1, 2, 3, 4];
    for item <- arr {
        total += item;
    } then {
        total += 10; // runs on normal exit -> 25 + 10 + 10 = 45
    } finally {
        total += 5;  // always runs -> 50
    }

    const picked = if total == 50 { yield 2 ** 3 ** 2; } else { yield 0; }; // 512
    const small: i24 = 100;
    const tag = ResultTag.Ok(7);
    const m = match tag {
        ResultTag.Ok(n) => n,
        ResultTag.Err(e) => -e,
    };
    return total + picked + (small as i64) + double_val![i64](m); // 50 + 512 + 100 + 14 = 676
}
)";
    auto res = jit_run_i64(src, OptLevel::O2);
    REQUIRE(res.has_value());
    CHECK(*res == 676);
}

TEST_CASE("E2E JIT executes f-strings with :x, :z base-62, alignment, and runtime bigint",
          "[codegen][jit][fstring][bigint]")
{
    const std::string src = R"(
fun main() -> String {
    const x: i64 = 255;
    const big: bigint = 100000000000000000000 + 23;
    const b62: i64 = 62;
    return f"hex={x:x}, b62={b62:z}, big={big}, ch={'A'}";
}
)";
    auto res = jit_run_str(src);
    REQUIRE(res.has_value());
    CHECK(*res == "hex=ff, b62=10, big=100000000000000000023, ch=A");
}

TEST_CASE("E2E JIT executes Region blocks, coroutines (cor/wait), and runtime Region/Channel/Trap invariants",
          "[codegen][jit][regions][coro]")
{
    // 1. JIT-executed `region` + `cor` + `wait`
    const std::string src = R"(
fun compute(a: i64, b: i64) -> i64 {
    return region work(capacity: 2048) {
        yield a * b + 1;
    };
}

fun main() -> i64 {
    const t1 = cor compute(6, 7);
    const t2 = cor compute(8, 9);
    return (wait t1) + (wait t2); // 43 + 73 = 116
}
)";
    auto res = jit_run_i64(src, OptLevel::O1);
    REQUIRE(res.has_value());
    CHECK(*res == 116);

    // 2. Region free lists, reset for reuse, and the generation check trap.
    SlangRegion* region = slang_rt_region_with_capacity(512);
    const uint64_t first_gen = slang_rt_region_gen(region);
    void* a = slang_rt_region_alloc(region, 40, 8);
    REQUIRE(a != nullptr);
    slang_rt_region_free(region, a, 40);
    CHECK(slang_rt_region_alloc(region, 33, 8) == a); // same 64-byte class
    CHECK(slang_rt_region_alloc(region, 33, 8) != a);
    for (int i = 0; i < 200; ++i) // spills into more slabs
        REQUIRE(slang_rt_region_alloc(region, 1000, 16) != nullptr);
    void* large = slang_rt_region_alloc(region, 5000, 16);
    REQUIRE(large != nullptr);
    slang_rt_region_free(region, large, 5000); // too large to list: ignored

    slang_rt_region_reset(region);
    CHECK(slang_rt_region_gen(region) == first_gen + 1);
    g_stale_traps.store(0);
    slang_rt_set_trap_handler(&test_trap_cb);
    slang_rt_check_gen(region, first_gen); // left over from before the reset
    slang_rt_set_trap_handler(nullptr);
    CHECK(g_stale_traps.load() == 1);
    // The memory is reused: the first block after a reset is the start of the
    // largest slab, and refilling it takes no new slabs.
    void* again = slang_rt_region_alloc(region, 16, 16);
    REQUIRE(again != nullptr);
    for (int i = 0; i < 200; ++i)
        REQUIRE(slang_rt_region_alloc(region, 1000, 16) != nullptr);
    slang_rt_region_drop(region); // reclaims every slab (0 ASan leaks)

    // 3. Runtime MPMC channel send/recv/close
    SlangChan* ch = slang_rt_chan_new(4);
    slang_rt_chan_send(ch, 10);
    slang_rt_chan_send(ch, 20);
    slang_rt_chan_close(ch);
    int32_t ok = 0;
    CHECK(slang_rt_chan_recv(ch, &ok) == 10);
    CHECK(ok == 1);
    CHECK(slang_rt_chan_recv(ch, &ok) == 20);
    CHECK(ok == 1);
    CHECK(slang_rt_chan_recv(ch, &ok) == 0);
    CHECK(ok == 0);
    slang_rt_chan_drop(ch);
}

TEST_CASE("AOT object emission (.o) and .slmod binary interface cache round-trip cleanly",
          "[codegen][aot][slmod]")
{
    const std::string src = R"(
pub struct Pair {
    a: i64;
    b: i64;
}

pub fun sum_pair(p: Pair) -> i64 {
    return p.a + p.b;
}
)";
    SourceBuffer buf("mod_test.sl", src);
    DiagnosticEngine diag;
    Parser p(buf, diag);
    auto parsed = p.parse_program();
    REQUIRE_FALSE(diag.has_errors());

    SemanticAnalyzer sema(diag);
    auto hir_mod = sema.analyze("demo.math", parsed.program);
    REQUIRE_FALSE(diag.has_errors());

    // Emit `.slmod` binary cache and round-trip verify.
    const auto tmp_dir = std::filesystem::temp_directory_path();
    const auto slmod_path = tmp_dir / "slang_test_demo_math.slmod";
    const auto obj_path = tmp_dir / "slang_test_demo_math.o";

    const auto hash = compute_source_hash(src);
    const auto art = extract_slmod(hir_mod, hash);
    REQUIRE(write_slmod_file(art, slmod_path).has_value());

    auto loaded = read_slmod_file(slmod_path);
    REQUIRE(loaded.has_value());
    CHECK(loaded->module_name == "demo.math");
    CHECK(loaded->source_hash == hash);
    REQUIRE(loaded->structs.size() == 1);
    CHECK(loaded->structs[0].name == "Pair");
    REQUIRE(loaded->functions.size() == 1);
    CHECK(loaded->functions[0].name == "sum_pair");

    // Emit native `.o` object file via LLVM 21 TargetMachine.
    LlvmBackendContext backend;
    auto llvm_mod = emit_llvm_ir(backend, hir_mod);
    REQUIRE(llvm_mod.has_value());
    REQUIRE(emit_object_file(**llvm_mod, obj_path, OptLevel::O2).has_value());
    CHECK(std::filesystem::exists(obj_path));
    CHECK(std::filesystem::file_size(obj_path) > 0);

    std::error_code ec;
    std::filesystem::remove(slmod_path, ec);
    std::filesystem::remove(obj_path, ec);
}

TEST_CASE("Synthesized Repr emits valid re-parseable simple_lang code and custom Display/Repr works",
          "[codegen][repr][fmt]")
{
    const std::string src = R"(
        struct Point {
            x: i64;
            y: i64;
        }
        enum Color {
            Red,
            Rgb(i64, i64, i64),
        }
        struct Boxed {
            pt: Point;
            col: Color;
            label: str;
            ch: char;
        }
        fun main() -> String {
            const b = Boxed.{
                pt: Point.{ x: 10, y: 20 },
                col: Color.Rgb(1, 2, 3),
                label: "hi\n\"sl\"",
                ch: '\n',
            };
            return f"{b:r}";
        }
    )";

    auto repr_res = jit_run_str(src);
    REQUIRE(repr_res.has_value());
    CHECK(*repr_res ==
          R"(Boxed.{ pt: Point.{ x: 10, y: 20 }, col: Color.Rgb(1, 2, 3), label: "hi\n\"sl\"", ch: '\n' })");

    // Re-parse the synthesized Repr output as a valid simple_lang expression.
    const std::string reparse_src =
        std::format("fun main() -> i64 {{ const x = {}; return 0; }}", *repr_res);
    SourceBuffer rbuf("repr_roundtrip.sl", reparse_src);
    DiagnosticEngine rdiag;
    Parser rp(rbuf, rdiag);
    auto rparsed = rp.parse_program();
    CHECK_FALSE(rdiag.has_errors());
}

TEST_CASE("Custom fmt/repr, print/eprintln/dbg, and region-scoped f-strings run leak-free",
          "[codegen][fmt][dbg]")
{
    const std::string custom_src = R"SLANG(
        struct Pair {
            a: i64;
            b: i64;

            fun fmt(self: *Self, buf: *mut FmtBuf) {
                buf.write_str(f"({self.a}, {self.b})");
            }

            fun repr(self: *Self, buf: *mut FmtBuf) {
                buf.write_str(f"Pair.{{ a: {self.a}, b: {self.b} }}");
            }
        }
        fun main() -> String {
            const p = Pair.{ a: 3, b: 4 };
            return f"{p}|{p:r}";
        }
    )SLANG";

    auto custom_res = jit_run_str(custom_src);
    REQUIRE(custom_res.has_value());
    CHECK(*custom_res == "(3, 4)|Pair.{ a: 3, b: 4 }");

    const std::string dbg_src = R"(
        fun main() -> i64 {
            const v = dbg(20 + 22);
            region r(capacity: 4096) {
                const s = f"val={v} hex={v:x}";
                println(s);
                eprintln(f"err_check={v}");
            }
            return v;
        }
    )";
    auto dbg_res = jit_run_i64(dbg_src);
    REQUIRE(dbg_res.has_value());
    CHECK(*dbg_res == 42);
}

TEST_CASE("Constructors, default params, safe zero-init, sized regions, tuples, @[...], and extern C work E2E",
          "[codegen][constructors][tuples][directives]")
{
    const std::string src = R"SLANG(
        extern "C" fun slang_rt_i64_pow(base: i64, exp: i64) -> i64;

        struct Counter {
            val: i64;

            fun new(init_val: i64 = 10) -> Self {
                return Counter.{ val: init_val };
            }
        }

        struct Box![T] {
            item: T;
            tag: i64;

            fun new(item: T, tag: i64 = 7) -> Self {
                return Box![T].{ item: item, tag: tag };
            }
        }

        @[inline]
        fun divmod(a: i64, b: i64) -> (i64, i64) {
            return (a / b, a % b);
        }

        @[noinline]
        @[unsafe]
        fun compute_in_region(n: i64) -> i64 {
            const x = region [4096] {
                var a: i64;
                var c: Counter;
                const b = Box![i64](5);
                const c2 = Counter(20);
                yield a + c.val + b.item + b.tag + c2.val;
            };
            const y = region scratch[n * 1024] {
                const (q, r) = divmod(17, 5);
                const tup = (q, r);
                yield tup.0 * 10 + tup.1;
            };
            const p = slang_rt_i64_pow(2, 4);
            return x + y + p;
        }

        fun main() -> i64 {
            return compute_in_region(4);
        }
    )SLANG";

    // x = 0 + 10 + 5 + 7 + 20 = 42
    // y = 3 * 10 + 2 = 32
    // p = 2 ** 4 = 16
    // total = 90
    auto res = jit_run_i64(src);
    REQUIRE(res.has_value());
    CHECK(*res == 90);

    const std::string tuple_repr_src = R"SLANG(
        fun main() -> String {
            const t = (3, "ok");
            return f"{t:r}";
        }
    )SLANG";
    auto trepr = jit_run_str(tuple_repr_src);
    REQUIRE(trepr.has_value());
    CHECK(*trepr == R"((3, "ok"))");
}

TEST_CASE("First-class functions, closures, nested capturing fun, ?, slices, bigrat/bigfloat, and anon structs work E2E",
          "[codegen][closures][try][slices][bignum]")
{
    const std::string clo_src = R"SLANG(
        fun double_it(x: i64) -> i64 { return x * 2; }
        fun apply(f: fun(i64) -> i64, x: i64) -> i64 { return f(x); }

        fun main() -> i64 {
            const k: i64 = 10;
            fun add_k[k](x: i64) -> i64 { return x + k; }
            const mul3 = fun(x: i64) -> i64 { return x * 3; };
            const sub_k = fun[k](x: i64) -> i64 { return x - k; };
            return apply(double_it, 5) + apply(add_k, 4) + apply(mul3, 6) + apply(sub_k, 25);
        }
    )SLANG";
    // 10 + 14 + 18 + 15 = 57
    auto clo_res = jit_run_i64(clo_src);
    REQUIRE(clo_res.has_value());
    CHECK(*clo_res == 57);

    const std::string try_slice_anon_src = R"SLANG(
        enum Res {
            Ok(i64),
            Err(i64),
        }

        fun step(ok: bool, v: i64) -> Res {
            if ok { return Res.Ok(v); }
            return Res.Err(-99);
        }

        fun run_try(fail: bool) -> Res {
            const a = step(true, 10)?;
            const b = step(not fail, 32)?;
            return Res.Ok(a + b);
        }

        fun main() -> String {
            const r_ok = match run_try(false) {
                Res.Ok(v) => v,
                Res.Err(e) => e,
            };
            const r_err = match run_try(true) {
                Res.Ok(v) => v,
                Res.Err(e) => e,
            };
            const s = "abcdef";
            const sub = s[1..4];
            const bytes = sub.as_bytes();
            const arr = [10, 20, 30, 40];
            const sl = arr[1..3];
            const rec = .{ id: r_ok, err: r_err, sub: sub, blen: bytes.len(), sl0: sl[0], sl_len: sl.len() };
            return f"{rec.id}:{rec.err}:{rec.sub}:{rec.blen}:{rec.sl0}:{rec.sl_len}";
        }
    )SLANG";
    auto tsa_res = jit_run_str(try_slice_anon_src);
    REQUIRE(tsa_res.has_value());
    CHECK(*tsa_res == "42:-99:bcd:3:20:2");

    const std::string bignum_src = R"SLANG(
        fun main() -> String {
            const r1 = bigrat.from_i64(1, 3);
            const r2 = bigrat.from_i64(1, 6);
            const rsum = r1 + r2;
            const bf = bigfloat.from_i64(2, 128).sqrt();
            return f"{rsum}|{bf:.6}";
        }
    )SLANG";
    auto bn_res = jit_run_str(bignum_src);
    REQUIRE(bn_res.has_value());
    CHECK(bn_res->starts_with("1/2|1.41421"));
}

TEST_CASE("Any, Union, type patterns, if const, select, and atomic intrinsics work E2E",
          "[codegen][jit][e2e][chunk5]")
{
    const std::string any_union_src = R"SLANG(
        enum Val {
            Num(i64),
            Text(str),
        }

        fun main() -> i64 {
            const a: Any = 42;
            const m_a = match a {
                x: i64 => x,
                s: str => 0,
                _ => -1,
            };
            const u: Union![i64, str] = "hi";
            const m_u = if const s: str = u {
                yield s.len() as i64;
            } else {
                yield 0;
            };
            const ev = Val.Num(77);
            const m_e = if const n: Val.Num = ev {
                yield n;
            } else {
                yield 0;
            };
            return m_a + m_u + m_e;
        }
    )SLANG";
    auto au_res = jit_run_i64(any_union_src);
    REQUIRE(au_res.has_value());
    CHECK(*au_res == 42 + 2 + 77);

    const std::string select_atomic_src = R"SLANG(
        @[intrinsic("atomic_load_i64")]
        fun atomic_load(p: *i64) -> i64;
        @[intrinsic("atomic_add_i64")]
        fun atomic_add(p: *mut i64, v: i64) -> i64;
        @[intrinsic("atomic_cmpxchg_i64")]
        fun atomic_cas(p: *mut i64, expected: i64, desired: i64) -> bool;

        fun main() -> i64 {
            var counter: i64 = 10;
            const prev = atomic_add(counter.&mut, 5);
            const cas_ok = atomic_cas(counter.&mut, 15, 20);
            const cur = atomic_load(counter.&);

            const ch1 = Chan![i64](4);
            const ch2 = Chan![i64](4);
            ch1 <- 100;
            var sel_val: i64 = 0;
            select {
                v <- ch1 {
                    sel_val = v;
                }
                ch2 <- 9 {
                    sel_val = 9;
                }
                _ {
                    sel_val = -1;
                }
            }
            var def_val: i64 = 0;
            select {
                v <- ch1 {
                    def_val = v;
                }
                _ {
                    def_val = 3;
                }
            }
            return prev + cur + sel_val + def_val + (if cas_ok { yield 1; } else { yield 0; });
        }
    )SLANG";
    auto sa_res = jit_run_i64(select_atomic_src);
    if (!sa_res) FAIL(sa_res.error());
    // prev(10) + cur(20) + sel_val(100) + def_val(3) + cas_ok(1) = 134
    CHECK(*sa_res == 134);
}

TEST_CASE("Enum payloads of any size round-trip through construction, match, ?, and repr",
          "[codegen][jit][e2e][enum]")
{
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
          "[codegen][jit][e2e][coro]")
{
    const std::string src = R"(
struct Pt { a: i64; b: i64; c: i64; }
fun work(n: i64) -> Pt { return Pt.{ a: n, b: n * 2, c: n * 3 }; }
fun main() -> i64 {
    const t = cor work(5);
    const p = wait t;
    if p.a + p.b + p.c != 30 { return -1; }

    const unclaimed = cor work(6); // dropped without wait: result box must not leak

    var ch: Chan![Pt] = Chan![Pt](4);
    ch <- work(1);
    ch <- work(2);
    ch <- work(3); // left queued: channel drop must free it
    const first = <-ch;
    if first.c != 3 { return -2; }
    var got: i64 = 0;
    select { m <- ch { got = m.b; } }
    if got != 4 { return -3; }

    var names: Chan![str] = Chan![str](1);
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
          "[codegen][jit][e2e][generics]")
{
    auto res = jit_run_i64(R"(
interface Sink { fun put(self: *mut Self, n: i64) -> i64; }
struct Acc { t: i64; fun put(self: *mut Self, n: i64) -> i64 { self.t += n; return self.t; } }
struct Wrap![T: Sink] {
    w: *mut T;
    fun new(w: *mut T, start: i64 = 1) -> Self { w.put(start); return Wrap![T].{ w: w }; }
    fun go![N: Numeric](self: *mut Self, n: N) -> i64 { return self.w.put(n as i64); }
    fun make(w: *mut T) -> Self { return Wrap![T].{ w: w }; }
}
fun pick![T](a: T, b: T, first: bool) -> T { if first { return a; } return b; }
fun main() -> i64 {
    var a = Acc.{ t: 0 };
    var w = Wrap(a.&mut);           // struct argument inferred, default used: t = 1
    const small: i32 = 4;
    w.go(small);                    // method argument inferred: t = 5
    var v = Wrap![Acc].make(a.&mut); // static method on a generic struct
    v.go(5);                        // literal falls back to i64: t = 10
    const x: i32 = pick(1, small, false); // literal adopts i32
    return a.t + (x as i64);        // 14
}
)");
    REQUIRE(res.has_value());
    CHECK(*res == 14);
}

TEST_CASE("Calls with wrong arity or uninferable type arguments are rejected",
          "[codegen][e2e][diag]")
{
    const auto rejects = [](const std::string& body) {
        auto res = jit_run_i64(
            "struct S { x: i64; fun of(x: i64) -> Self { return S.{ x: x }; }\n"
            "  fun add(self: *Self, y: i64) -> i64 { return self.x + y; } }\n"
            "enum E { V(i64), N }\n"
            "fun f(a: i64, b: i64 = 2) -> i64 { return a + b; }\n"
            "fun none![T]() -> i64 { return 0; }\n"
            "fun main() -> i64 { const s = S.of(1); " + body + " return 0; }");
        return !res.has_value() && res.error() == "sema error";
    };
    CHECK_FALSE(rejects("f(1); s.add(2); const e = E.V(1);"));
    CHECK(rejects("f();"));
    CHECK(rejects("f(1, 2, 3);"));
    CHECK(rejects("s.add();"));
    CHECK(rejects("S.of();"));
    CHECK(rejects("const e = E.V();"));
    CHECK(rejects("const e = E.V(1, 2);"));
    CHECK(rejects("none();"));
}

TEST_CASE("Owned values are destroyed exactly once on every exit path",
          "[codegen][jit][e2e][ownership]")
{
    // Each destructor appends its id as a decimal digit to `log`.
    const std::string src = R"(
// Destructors note their id in a Log shared by every D.
struct Log { v: i64; }
@[unsafe]
fun note(log: *Log, id: i64) { const p = log as usize as *mut Log; p.v = p.v * 10 + id; }
@[unsafe]
fun reset(log: *Log) { const p = log as usize as *mut Log; p.v = 0; }
struct D {
    id: i64;
    log: *Log;
    fun drop(self: *mut Self) { note(self.log, self.id); }
}
struct Two { a: D; b: D; }
enum RD { Ok(D), Err(i64) }
enum RI { Ok(i64), Err(i64) }
fun mk(id: i64, log: *Log) -> D { return D.{ id: id, log: log }; }
fun keep(log: *Log) -> D { const a = mk(1, log); const b = mk(2, log); return a; }
fun get(ok: bool, log: *Log) -> RD {
    if ok { return RD.Ok(mk(3, log)); }
    return RD.Err(0);
}
fun early(ok: bool, log: *Log) -> RI {
    const a = mk(4, log);
    const t = Two.{ a: mk(5, log), b: get(ok, log)? };
    return RI.Ok(t.b.id);
}
fun maybe_drop(flag: bool, log: *Log) {
    const c = mk(8, log);
    if flag { drop(move c); note(log, 9); }
}
fun with_finally(log: *Log) -> i64 {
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
    const log = Log.{ v: 0 };
    const l = log.&;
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
          "[codegen][jit][e2e][ownership]")
{
    auto res = jit_run_i64(R"(
fun bump(n: bigint) -> bigint { return n + 1; }
fun feed(ch: Chan![bigint], n: bigint) { ch <- n; }
fun main() -> i64 {
    var a: bigint = 5;
    var b = a;
    b += 10;
    const c = bump(a);
    if a != 5 or b != 15 or c != 6 { return -1; }
    const ch = Chan![bigint](2);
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
          "[codegen][jit][e2e][coro]")
{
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

TEST_CASE("Moves of owned values are checked", "[codegen][e2e][ownership][diag]")
{
    const auto codes = [](const std::string& body) {
        const std::string src =
            "struct D { id: i64; fun drop(self: *mut Self) {} }\n"
            "struct H { d: D; }\n"
            "enum O { Some(D), None }\n"
            "fun take(d: D) {}\n"
            "fun main() -> i64 { " + body + " return 0; }";
        SourceBuffer buf("own.sl", src);
        DiagnosticEngine diag;
        Parser p(buf, diag);
        auto parsed = p.parse_program();
        SemanticAnalyzer sema(diag);
        (void)sema.analyze("own", parsed.program);
        std::vector<std::string> out;
        for (const auto& d : diag.diagnostics())
            out.push_back(d.code);
        return out;
    };
    using V = std::vector<std::string>;
    CHECK(codes("const a = D.{ id: 1 }; take(move a);") == V{});
    CHECK(codes("const a = D.{ id: 1 }; take(a);") == V{"S0023"});
    CHECK(codes("const a = D.{ id: 1 }; take(move a); take(move a);") ==
          V{"S0012"});
    CHECK(codes("const a = D.{ id: 1 }; if true { take(move a); } take(move a);") ==
          V{"S0012"});
    CHECK(codes("const a = D.{ id: 1 }; for { take(move a); }") == V{"S0012"});
    CHECK(codes("var a = D.{ id: 1 }; for { take(move a); a = D.{ id: 2 }; }") ==
          V{});
    CHECK(codes("const h = H.{ d: D.{ id: 1 } }; take(h.d);") == V{"S0024"});
    CHECK(codes("const o = O.Some(D.{ id: 1 }); "
                "match o { O.Some(x) => { take(move x); }, O.None => {}, }") ==
          V{"S0024"});
    CHECK(codes("const o = O.Some(D.{ id: 1 }); "
                "match move o { O.Some(x) => { take(move x); }, O.None => {}, }") ==
          V{});
    CHECK(codes("const a: Any = D.{ id: 1 };") == V{"S0025"});
    CHECK(codes("var a = D.{ id: 1 }; a.drop();") == V{"S0026"});
    CHECK(codes("const o = O.None; match o { O.Some(3) => {}, _ => {}, }") ==
          V{"S0027"});
}

TEST_CASE("Enum payloads with padding are sized with the target's alignment",
          "[codegen][jit][e2e][enum]")
{
    // i64 aligns to 8 here but to 4 in LLVM's default layout; with the latter
    // the payload came out one word short and lost the trailing bools.
    auto res = jit_run_i64(R"(
struct M { a: u64; m: u32; t: i64; b: bool; c: bool; }
enum Res { Ok(M), Err(i64) }
fun mk(kind: i32) -> Res {
    return Res.Ok(M.{ a: 1, m: 2, t: 3, b: kind == 2, c: kind == 1 });
}
fun score(r: Res) -> i64 {
    return match r {
        Res.Ok(m) => if m.b and not m.c { yield 1; } elif m.c and not m.b { yield 2; } else { yield 9; },
        Res.Err(_) => 8,
    };
}
fun main() -> i64 { return score(mk(2)) * 10 + score(mk(1)); }
)");
    REQUIRE(res.has_value());
    CHECK(*res == 12);
}

TEST_CASE("Generic enum variants take their type arguments from the context",
          "[codegen][jit][e2e][enum]")
{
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
)").has_value());
}

TEST_CASE("Comparison operators cover strings and NaN and reject compound types",
          "[codegen][jit][e2e]")
{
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

    for (const char* body :
         {"const p = (1, 2); const q = (1, 2); if p == q { return 1; }",
          "var s = \"a\"; s += \"b\";", "if \"a\" == 1 { return 1; }"}) {
        auto bad = jit_run_i64(std::string("fun main() -> i64 { ") + body +
                               " return 0; }");
        REQUIRE_FALSE(bad.has_value());
        CHECK(bad.error() == "sema error");
    }
}

TEST_CASE("Addresses taken inside a region fit plain pointer parameters and fields",
          "[codegen][jit][e2e][regions]")
{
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
          "[codegen][e2e]")
{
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
)").has_value());
}

TEST_CASE("A labelled region takes its type from nested yields",
          "[codegen][e2e]")
{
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

TEST_CASE("Types without a JSON form are diagnosed", "[codegen][e2e]")
{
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

TEST_CASE("match compares strings, big numbers, and booleans", "[codegen][e2e][match]")
{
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

TEST_CASE("Numbers convert between widths and to arbitrary precision",
          "[codegen][e2e][bignum]")
{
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

TEST_CASE("An array is usable where a slice is expected", "[codegen][e2e]")
{
    const auto res = jit_run_i64(R"SLANG(
        struct S { x: []i64; }
        fun second(x: []i64) -> i64 { return x[1]; }
        fun main() -> i64 {
            const a = [1, 2];
            const s = S.{ x: a };
            const z: []i64 = [7, 8];
            const i: u8 = 1;
            return second(a) * 1000 + s.x[1] * 100 + second([3, 4]) * 10 + z[i];
        }
    )SLANG");
    REQUIRE(res.has_value());
    CHECK(*res == 2248);
}

TEST_CASE("Closures own their environment and may outlive their creator",
          "[codegen][e2e][closures][ownership]")
{
    const auto res = jit_run_i64(R"SLANG(
        struct D { count: *mut i64; fun drop(self: *mut Self) { self.count.* += 1; } }
        fun add(k: i64) -> fun(i64) -> i64 { return fun[k](x: i64) -> i64 { return x + k; }; }
        fun comp(f: fun(i64) -> i64, g: fun(i64) -> i64) -> fun(i64) -> i64 {
            return fun[f, g](x: i64) -> i64 { return g(f(x)); };
        }
        fun hold(d: D) -> fun() -> i64 { return fun[move d]() -> i64 { return 1; }; }
        fun text(k: bigint) -> fun() -> String { return fun[k]() -> String { return f"{k}"; }; }
        fun main() -> i64 {
            const f = add(5);
            const g = add(9);
            if f(1) * 100 + g(1) != 610 { return 1; }

            var h = comp(f, g);
            for var i = 0; i < 3; i += 1 { h = comp(h, h); }
            if h(0) != 112 { return 2; }

            // The environment goes with its last copy.
            var drops = 0;
            {
                const a = hold(D.{ count: drops.&mut });
                { const b = a; if b() != 1 { return 3; } }
                if drops != 0 { return 4; }
            }
            if drops != 1 { return 5; }

            // A closure builds strings in the caller's region, or outside any.
            const s = text(100000000000000000000);
            if s() != "100000000000000000000" { return 6; }
            region r { if s() != "100000000000000000000" { return 7; } }

            const ch = Chan![fun(i64) -> i64](1);
            ch <- add(7);
            const received = <-ch;
            return received(0) * 10;
        }
    )SLANG");
    REQUIRE(res.has_value());
    CHECK(*res == 70);
}

TEST_CASE("Coroutines run function values", "[codegen][e2e][closures][coro]")
{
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

TEST_CASE("An Any outlives the function that filled it", "[codegen][e2e][any]")
{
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
          "[codegen][e2e][enum]")
{
    auto res = jit_run_i64(R"(
struct Node { v: i64; next: Link; }
enum Link { None, Some(Node) }
fun main() -> i64 { const l = Link.None; return 0; }
)");
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error() == "sema error");
}

TEST_CASE("OS syscall shims, epoll netpoller, and sync primitives work cleanly",
          "[runtime][os][epoll][sync]")
{
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "slang_rt_os_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    // 1. rt_os: open/write/pread/ftruncate/chmod/stat/rename/unlink + getcwd/getrandom/clock_ns
    const std::string p1 = (tmp / "a.txt").string();
    const std::string p2 = (tmp / "b.txt").string();
    const int32_t fd = slang_rt_os_open(p1.data(), static_cast<int64_t>(p1.size()),
                                        1 | 2 | 4 | 8, 0644);
    REQUIRE(fd >= 0);
    const char* msg = "hello world";
    CHECK(slang_rt_os_write(fd, reinterpret_cast<const uint8_t*>(msg), 11) == 11);
    CHECK(slang_rt_os_ftruncate(fd, 5) == 0);
    uint8_t rbuf[16] = {};
    CHECK(slang_rt_os_pread(fd, rbuf, 16, 0) == 5);
    CHECK(std::memcmp(rbuf, "hello", 5) == 0);
    CHECK(slang_rt_os_fchmod(fd, 0600) == 0);
    int64_t st_sz = 0;
    uint32_t st_mode = 0;
    int32_t st_kind = -1;
    int64_t st_mtime = 0;
    CHECK(slang_rt_os_fsync(fd) == 0);
    CHECK(slang_rt_os_fstat(fd, &st_sz, &st_mode, &st_kind, &st_mtime) == 0);
    CHECK(st_sz == 5);
    CHECK((st_mode & 0777U) == 0600U);
    CHECK(st_kind == 2);
    CHECK(st_mtime > 0);
    // A NUL byte must not cut the path short and reach another file.
    const std::string nul_path = p1 + std::string("\0x", 2);
    CHECK(slang_rt_os_unlink(nul_path.data(),
                             static_cast<int64_t>(nul_path.size())) == -EINVAL);
    CHECK(slang_rt_os_close(fd) == 0);

    CHECK(slang_rt_os_rename(p1.data(), static_cast<int64_t>(p1.size()),
                             p2.data(), static_cast<int64_t>(p2.size())) == 0);
    CHECK(slang_rt_os_unlink(p2.data(), static_cast<int64_t>(p2.size())) == 0);

    uint8_t cwd_buf[512] = {};
    CHECK(slang_rt_os_getcwd(cwd_buf, sizeof(cwd_buf)) > 0);
    uint8_t rnd[16] = {};
    CHECK(slang_rt_os_getrandom(rnd, 16) == 16);
    CHECK(slang_rt_os_clock_ns() > 0);

    // 2. rt_net_poll: loopback UDP epoll readiness
    const int32_t srv = slang_rt_os_socket(1, 2, 0);
    const int32_t cli = slang_rt_os_socket(1, 2, 0);
    REQUIRE(srv >= 0);
    REQUIRE(cli >= 0);
    const uint32_t lo_be = 0x0100007fU; // 127.0.0.1 in little-endian u32
    REQUIRE(slang_rt_os_bind_v4(srv, lo_be, 0) == 0);
    const int32_t port = slang_rt_os_getsockname_port_v4(srv);
    REQUIRE(port > 0);
    CHECK(slang_rt_poll_wait(srv, 1, 0) == 0); // not readable yet
    const char* ping = "ping";
    CHECK(slang_rt_os_sendto_v4(cli, reinterpret_cast<const uint8_t*>(ping), 4,
                                lo_be, static_cast<uint16_t>(port)) == 4);
    CHECK((slang_rt_poll_wait(srv, 1, 1000) & 1) != 0);
    uint8_t ubuf[16] = {};
    uint32_t peer_ip = 0;
    uint16_t peer_port = 0;
    CHECK(slang_rt_os_recvfrom_v4(srv, ubuf, sizeof(ubuf), &peer_ip,
                                  &peer_port) == 4);
    CHECK(std::memcmp(ubuf, "ping", 4) == 0);
    CHECK(slang_rt_os_close(cli) == 0);
    CHECK(slang_rt_os_close(srv) == 0);

    // 3. rt_sync: Mutex, Semaphore, WaitGroup across threads
    SlangMutex* mu = slang_rt_mutex_new();
    SlangSemaphore* sem = slang_rt_sem_new(2);
    SlangWaitGroup* wg = slang_rt_wg_new();
    int64_t shared_sum = 0;
    slang_rt_wg_add(wg, 4);
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&]() {
            slang_rt_sem_acquire(sem);
            slang_rt_mutex_lock(mu);
            shared_sum += 10;
            slang_rt_mutex_unlock(mu);
            slang_rt_sem_release(sem);
            slang_rt_wg_done(wg);
        });
    }
    slang_rt_wg_wait(wg);
    for (auto& t : threads)
        t.join();
    CHECK(shared_sum == 40);
    slang_rt_wg_drop(wg);
    slang_rt_sem_drop(sem);
    slang_rt_mutex_drop(mu);

    fs::remove_all(tmp, ec);
}
