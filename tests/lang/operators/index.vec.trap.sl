//@ rule: op.place
//@ trap: RT0010
import std.collections;
fun main() {
    var v = collections.Vec![i64]();
    v.push(1);
    v.push(2);
    const i = -1; _ = v[i];
}
