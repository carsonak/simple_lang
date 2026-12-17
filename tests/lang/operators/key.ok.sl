//@ rule: trap.key
import std.collections;
fun main() {
    var m = collections.HashMap![String, i64]();
    _ = m.insert(String("b"), 1);
    m["b"] = 4;
}
