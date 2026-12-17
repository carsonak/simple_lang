//@ rule: op.place
//@ trap: RT0011
import std.collections;
fun main() {
    var v = collections.Vec![i64]();
    v.push(1);
    v.push(2);
    _ = v[2..1];
}
