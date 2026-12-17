//@ rule: trap.memory
import std.collections;
fun main() {
    var b = collections.ByteBuf();
    b.reserve(100);
    b.push_str("abc");
    const none = collections.Vec![i64](cap: 0);
    println(f"{b.len()} {none.cap()}");
}
