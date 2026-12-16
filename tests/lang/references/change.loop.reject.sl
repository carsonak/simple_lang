//@ rule: ref.change
import std.collections;
import std.core;
fun main() {
    var v: collections.Vec![i64];
    v.push(1);
    var p: core.Option![*i64] = core.Option.None;
    for i <- 0..100 {
        match p { core.Option.Some(x) => { println(f"{x.*}"); } core.Option.None => {} } //~ S0042
        p = v.get(0);
        v.push(i);
    }
}
