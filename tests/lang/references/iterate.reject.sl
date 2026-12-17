//@ rule: op.iter
import std.collections;
fun main() {
    var m = collections.HashMap![String, i64]();
    _ = m.insert(String("a"), 1);
    var last = "";
    for key, value <- m { println(key); last = key.as_str(); }
    _ = m.insert(String("b"), 2);
    println(last); //~ S0042
    var d = collections.Deque![String]();
    for x <- d { //~ S0042
        d.clear();
        println(x); //~ S0042
    }
}
