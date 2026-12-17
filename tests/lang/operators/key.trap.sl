//@ rule: trap.key
//@ trap: RT0019
import std.collections;
fun main() {
    var m = collections.HashMap![String, i64]();
    _ = m.insert(String("a"), 1);
    m["b"] = 4;
}
