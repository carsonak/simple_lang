//@ rule: trap.memory
//@ trap: RT0003
import std.collections;
fun main() {
    var b = collections.ByteBuf();
    b.push_str("abc");
    b.reserve(-1 as usize);
    b.push_str("abc");
}
