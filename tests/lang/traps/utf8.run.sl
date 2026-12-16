//@ rule: trap.utf8
import std.collections;
fun main() {
    var b = collections.ByteBuf();
    b.push_byte(195);
    b.push_byte(169);
    println(b.as_str());
}
