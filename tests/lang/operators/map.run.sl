//@ rule: op.place
import std.collections;
fun main() {
    var m = collections.HashMap![String, i64]();
    _ = m.insert(String("a"), 1);
    m["a"] += 4;
    m[f"{"a"}" as str] = m["a"] * 2;
    println(f"{m["a"]} {m.get_or("a", 0)} {m.get_or("b", -1)}");
    var names = collections.HashMap![i64, String]();
    _ = names.insert(3, String("x"));
    names[3].push_str("y");
    names[3] = f"{names[3]}z";
    println(names[3]);
    var d = collections.Deque![i64]();
    d.push_back(1);
    d.push_front(2);
    d[1] = d[0] + 5;
    println(f"{d[0]} {d[1]} {d.get_or(2, 8)}");
}
