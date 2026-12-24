//@ rule: ref.coroutine
//@ rule: share.coroutines
import std.collections;
import std.core;
struct Raw { at: RawPtr; n: i64; @[unsafe] fun new() -> Self { return Raw.{ at: 0 as RawPtr, n: 1 }; } }
fun counter() -> fun() -> i64 { const c = core.Cell(0); return fun[move c]() -> i64 { return c.get(); }; }
// Puts closures that share something into a place of the caller.
fun fill(out: *mut collections.Vec![fun() -> i64], c: core.Rc![i64]) { out.push(fun[move c]() -> i64 { return c.*; }); }
fun fill_one(out: *mut fun() -> i64) { const c = core.Cell(0); out.* = fun[move c]() -> i64 { return c.get(); }; }
fun run(f: fun() -> i64) -> i64 { return wait cor f(); } //~ S0043
fun main() {
    const rc = core.Rc(1);
    const f = fun[move rc]() -> i64 { return rc.*; };
    const a = cor f(); //~ S0043
    const b = cor counter()(); //~ S0043
    const raw = Raw();
    const c = cor fun[move raw]() -> i64 { return raw.n; }(); //~ S0043
    var jobs = collections.Vec![fun() -> i64]();
    fill(jobs.&mut, core.Rc(1));
    const job = jobs[0];
    const d = cor job(); //~ S0043
    var one = fun() -> i64 { return 1; };
    fill_one(one.&mut);
    const e = cor one(); //~ S0043
    println(f"{wait d} {wait e}");
    println(f"{wait a} {wait b} {wait c} {run(f)}");
}
