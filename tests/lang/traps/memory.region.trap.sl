//@ rule: trap.memory
//@ trap: RT0003
import std.collections;
fun main() {
    region {
        var small = collections.Vec![i64]();
        small.push(1);
        const v = collections.Vec![i64](cap: -1 as usize);
        println(f"{v.cap()}");
    }
}
