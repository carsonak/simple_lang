//@ rule: ref.coroutine
//@ rule: share.coroutines
import std.core;
struct Raw { at: RawPtr; n: i64; @[unsafe] fun new() -> Self { return Raw.{ at: 0 as RawPtr, n: 1 }; } }
fun counter() -> fun() -> i64 { const c = core.Cell(0); return fun[move c]() -> i64 { return c.get(); }; }
fun run(f: fun() -> i64) -> i64 { return wait cor f(); } //~ S0043
fun main() {
    const rc = core.Rc(1);
    const f = fun[move rc]() -> i64 { return rc.get().*; };
    const a = cor f(); //~ S0043
    const b = cor counter()(); //~ S0043
    const raw = Raw();
    const c = cor fun[move raw]() -> i64 { return raw.n; }(); //~ S0043
    println(f"{wait a} {wait b} {wait c} {run(f)}");
}
