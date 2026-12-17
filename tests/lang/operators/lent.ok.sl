//@ rule: op.place
import std.collections;
import std.core;
fun main() {
    var v = collections.Vec![i64]();
    v.push(1);
    const p = v[0].&;
    println(p.*);
    v.push(2);
    const part = v[0..1];
    println(part[0]);
    v[0] = v[1] + v[0];
    v[v.len() - 1] = v[0];
    var o = core.Owned(String("a"));
    const text = o.*.as_str();
    println(text);
    o.*.push_str("b");
    const made = core.Rc(5);
    const kept = made.*.&;
    println(kept.*);
}
