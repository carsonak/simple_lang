//@ rule: ref.coroutine
//@ rule: share.coroutines
import std.core;
import std.sync;
@[coroutines(any)]
struct Raw { at: RawPtr; n: i64; @[unsafe] fun new() -> Self { return Raw.{ at: 0 as RawPtr, n: 1 }; } }
fun adder(a: i64) -> fun() -> i64 { return fun[a]() -> i64 { return a + 1; }; }
fun main() {
    const shared = core.Arc(sync.Mutex(1));
    const f = fun[move shared]() -> i64 { return shared.get().lock().get().*; };
    const a = cor f();
    const b = cor adder(3)();
    const raw = Raw();
    const c = cor fun[move raw]() -> i64 { return raw.n; }();
    println(f"{wait a} {wait b} {wait c}");
}
