//@ rule: trap.memory
import std.collections;
fun main() {
    const v = collections.Vec![i64](1000);
    println(f"{v.len()}");
}
