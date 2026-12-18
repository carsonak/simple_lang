//@ rule: op.iter
import std.collections;
fun main() {
    var m = collections.HashMap![String, i64]();
    _ = m.insert(String("a"), 1);
    var last = "";
    for key, _value <- m { println(key); last = key.as_str(); }
    println(last);
    _ = m.insert(String("b"), 2);
    var d = collections.Deque![String]();
    for x <- d { println(x); d.clear(); break; }
}
