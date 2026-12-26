//@ rule: trap.memory
//@ trap: RT0003
import std.collections;
fun main() {
    var b = collections.ByteBuf();
    b.extend("abc" as []u8);
    b.reserve(-1 as usize);
    b.extend("abc" as []u8);
}
