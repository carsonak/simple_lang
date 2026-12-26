//@ rule: trap.memory
import std.collections;
fun main() {
    var b = collections.ByteBuf();
    b.reserve(100);
    b.extend("abc" as []u8);
    const none = collections.Vec![i64](cap: 0);
    println(f"{b.len()} {none.cap()}");
}
