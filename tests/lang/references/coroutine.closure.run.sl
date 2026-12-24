//@ rule: ref.coroutine
//@ rule: share.coroutines
import std.collections;
import std.sync;
@[coroutines(any)]
struct Raw { at: RawPtr; n: i64; @[unsafe] fun new() -> Self { return Raw.{ at: 0 as RawPtr, n: 1 }; } }
fun adder(a: i64) -> fun() -> i64 { return fun[a]() -> i64 { return a + 1; }; }
fun fill(out: *mut collections.Vec![fun() -> i64], a: i64) { out.push(fun[a]() -> i64 { return a; }); }
fun main() {
    var jobs = collections.Vec![fun() -> i64]();
    fill(jobs.&mut, 7);
    const job = jobs[0];
    println(wait cor job());
    const shared = sync.Arc(sync.Mutex(1));
    const f = fun[move shared]() -> i64 { return shared.lock().*; };
    const a = cor f();
    const b = cor adder(3)();
    const raw = Raw();
    const c = cor fun[move raw]() -> i64 { return raw.n; }();
    println(f"{wait a} {wait b} {wait c}");
}
