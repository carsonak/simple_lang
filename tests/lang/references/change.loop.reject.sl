//@ rule: ref.change
import std.collections;
fun main() {
    var v: collections.Vec![i64];
    v.push(1);
    var p: Option![*i64] = Option.None;
    for i <- 0..100 {
        match p { Option.Some(x) => { println(f"{x.*}"); } Option.None => {} } //~ S0042
        p = v.get(0);
        v.push(i);
    }
}
