//@ rule: trap.index
import std.collections;
fun main() {
    var v = collections.Vec![i64](cap: 4);
    v.push(1);
    v.push(2);
    v.set(1, 5);
    v.swap(0, 1);
    v.swap(1, 1);
    println(f"{v.get(0).map(fun(x: *i64) -> i64 { return x.*; }).unwrap_or(0)}");
}
