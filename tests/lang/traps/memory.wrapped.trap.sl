//@ rule: trap.memory
//@ trap: RT0003
import std.collections;
fun main() {
    // The size in bytes does not fit its type: 2^64 + 8 would become 8.
    var v = collections.Vec![i64](cap: (1 << 61) + 1);
    v.push(1);
    v.push(2);
}
