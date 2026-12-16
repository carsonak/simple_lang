//@ rule: ref.signature
import std.collections as col;
fun keep(dst: *mut col.Vec![str], s: *String) { dst.push(s.as_str()); } //~ S0041
fun first(src: *col.Vec![str]) -> str { return src.as_slice()[0]; }
fun copy(dst: *mut col.Vec![str], src: *col.Vec![str]) { dst.push(src.as_slice()[0]); }
fun fill(xs: []mut String) { xs[0] = String("new"); }
fun inner() {
    var s = String("inner");
    var v: col.Vec![str];
    v.push(s.as_str());
    const r = first(v.&);
    s.clear();
    println(r); //~ S0042
}
fun outer() {
    var d: col.Vec![str];
    {
        const s = String("inner");
        var v: col.Vec![str];
        v.push(s.as_str());
        copy(d.&mut, v.&);
    }
    println(d.as_slice()[0]); //~ S0041
}
fun main() {
    var a = [String("first"), String("second")];
    const r = a[0].as_str();
    fill(a[..]);
    println(r); //~ S0042
}
