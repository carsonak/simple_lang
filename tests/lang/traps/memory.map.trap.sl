//@ rule: trap.memory
//@ trap: RT0003
import std.collections;
fun main() {
    println("before");
    const _m = collections.HashMap![u8, u16](cap: 1 << 61);
}
