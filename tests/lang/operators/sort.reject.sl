//@ rule: op.compare
import std.collections;
struct Plain { x: i64; }
fun main() {
    var v: collections.Vec![Plain];
    collections.sort(v[..]); //~ S0008
    var f = [1.5, 0.5];
    collections.sort(f[..]); //~ S0008
    const fixed = [2, 1];
    collections.sort(fixed[..]); //~ S0005
}
