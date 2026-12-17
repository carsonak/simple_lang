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
struct Source { data: []u8; fun keep(self: *mut Self, s: []mut u8) { self.data = s[..]; } } //~ S0041
struct Open { data: []mut u8; fun keep(self: *mut Self, s: []mut u8) { self.data = s; } }
fun weaker(s: []mut u8) -> []u8 { return s[..]; }
fun kept() {
    var a: [2]u8 = [1, 2];
    var b: [2]u8 = [3, 4];
    var o = Open.{ data: a[..] };
    o.keep(b[..]);
    b[0] = 9;
    println(o.data[0]); //~ S0042
    const w = weaker(b[..]);
    b[0] = 8;
    println(w[0]); //~ S0042
}
struct Place { x: i64; name: String; }
fun x_of(p: *Place, near: *Place) -> *i64 { return p.x.&; }
fun name_of(p: *Place, near: str) -> str { return p.name as str; }
fun main() {
    const at = Place.{ x: 4, name: String("a") };
    const x = x_of(at.&, Place.{ x: 5, name: String("b") }.&);
    println(x.*); //~ S0041
    const name = name_of(at.&, f"text {1}" as str);
    println(name); //~ S0041
    var a = [String("first"), String("second")];
    const r = a[0].as_str();
    fill(a[..]);
    println(r); //~ S0042
}
