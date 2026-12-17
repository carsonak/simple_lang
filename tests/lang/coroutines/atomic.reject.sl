//@ rule: share.atomic
import std.core;
import std.sync;
struct P { x: i64; }
fun main() {
    const a = sync.Atomic![u128]();        //~ S0008
    const b = sync.Atomic![P]();           //~ S0008
    const c = sync.Atomic![f64]();         //~ S0008
    const d = sync.Atomic![u7]();          //~ S0008
    const e = sync.Atomic![bool]();
    _ = e.fetch_add(true);                 //~ S0008
    const f = sync.Atomic![str]();         //~ S0008
    const g = sync.Atomic(5);              //~ S0016
}
fun g![T: Word](a: T) -> T { return a + a; } //~ S0028
