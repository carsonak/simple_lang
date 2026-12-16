//@ rule: trap.utf8
//@ trap: RT0012
import std.collections;
fun main() {
    var b = collections.ByteBuf();
    b.push_byte(195);
    println(b.as_str());
}
