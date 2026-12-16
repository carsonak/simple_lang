//@ rule: ref.change
import std.collections;
fun both(a: *mut i64, b: *i64) {}
fun f(v: *mut collections.Vec![i64]) -> i64 {
    const s = v.as_slice();
    v.push(1);
    return s[0]; //~ S0042
}
fun g() -> i64 {
    var x = 1;
    const p = x.&;
    x = 2;
    both(x.&mut, x.&); //~ S0042
    return p.*; //~ S0042
}
