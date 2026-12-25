//@ rule: type.function_coroutines
import std.collections;
import std.core;
fun unmarked(f: fun(i64) -> i64) -> i64 { const t = cor f(1); return wait t; } //~ S0043
fun both(f: @[coroutines(any)] fun(i64) -> i64) -> i64 {
    const a = cor f(1);
    const b = cor f(2);
    return wait a + wait b;
}
fun passed_on(f: fun(i64) -> i64) -> i64 { return both(f); } //~ S0043
fun main() {
    const cache = core.Rc(1);
    println(both(fun[move cache](x: i64) -> i64 { return cache.* + x; })); //~ S0043
    const other = core.Rc(2);
    const f = fun[move other](x: i64) -> i64 { return other.* + x; };
    println(both(f)); //~ S0043
    var n = 0;
    const p = n.&mut;
    println(both(fun[p](x: i64) -> i64 { p.* += x; return x; })); //~ S0043
    region {
        var v = collections.Vec.from([1]);
        v.push(2);
        println(both(fun[move v](x: i64) -> i64 { return v[0] + x; })); //~ S0043
    }
}
struct Bad { f: @[coroutines(one)] fun(); } //~ S0052
