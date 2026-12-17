//@ rule: trap.memory
//@ trap: RT0003
import std.collections;
fun main() {
    const v = collections.Vec![i64](cap: 1 << 58);
    println(f"{v.len()}");
}
