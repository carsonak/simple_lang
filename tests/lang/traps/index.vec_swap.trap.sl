//@ rule: trap.index
//@ trap: RT0010
import std.collections;
fun main() {
    var v = collections.Vec![i64](cap: 4);
    v.push(1);
    v.swap(0, 1);
}
