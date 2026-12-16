//@ rule: fun.capture
import std.collections as col;
fun main() {
    const k = 3;
    var n = 1;
    const s = String("owned");
    var v: col.Vec![i64];
    const a = fun[n]() { n += 1; }; //~ S0005
    const b = fun[k.&mut]() { k.* = 1; }; //~ S0005
    const c = fun[s]() -> usize { return s.len(); }; //~ S0023
    const d = fun[move v]() { v.push(1); }; //~ S0005
    const e = fun[missing]() { }; //~ S0006
    const f = fun() -> i64 { return n; }; //~ S0006
}
