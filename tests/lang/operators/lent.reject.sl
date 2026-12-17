//@ rule: op.place
import std.collections;
import std.core;
fun main() {
    var v = collections.Vec![i64]();
    v.push(1);
    const p = v[0].&;
    v.push(2);
    println(p.*); //~ S0042
    const part = v[0..1];
    v[0] = 3;
    println(part[0]); //~ S0042
    var o = core.Owned(String("a"));
    const text = o.*.as_str();
    o.*.push_str("b");
    println(text); //~ S0042
    const name = o.&;
    _ = o.replace(String("c"));
    println(name.*); //~ S0042
    const gone = core.Rc(5).*.&;
    println(gone.*); //~ S0041
}
