//@ rule: ref.signature
import std.collections as col;
struct W { v: *mut col.Vec![i64]; }
fun keep(dst: *mut col.Vec![str], s: str) { dst.push(s); }
fun first(src: *col.Vec![str]) -> str { return src.as_slice()[0]; }
fun copy(dst: *mut col.Vec![str], src: *col.Vec![str]) { dst.push(src.as_slice()[0]); }
fun fill(xs: []mut String) { xs[0] = String("new"); }
struct Source { data: []u8; fun read(self: *mut Self, into: []mut u8) { into[0] = self.data[0]; self.data = self.data[1..]; } }
struct Reader { src: *mut Source; fun read(self: *mut Self, into: []mut u8) { self.src.read(into); } }
fun weaker(s: []mut u8) -> []u8 { return s; }
fun change(w: W) { w.v.push(7); w.v.push(8); }
fun main() {
    const s = String("inner");
    var d: col.Vec![str];
    {
        var v: col.Vec![str];
        keep(v.&mut, s.as_str());
        copy(d.&mut, v.&);
        println(first(v.&));
    }
    println(d.as_slice()[0]);
    var a = [String("first"), String("second")];
    fill(a[..]);
    println(a[0].as_str());
    var n: col.Vec![i64];
    change(W.{ v: n.&mut });
    // Both hold a `[]u8`, but do not keep the `[]mut u8` that they fill.
    var src = Source.{ data: "abc".as_bytes() };
    var r = Reader.{ src: src.&mut };
    var buf: [1]u8;
    r.read(buf[..]);
    buf[0] += 1;
    r.read(buf[..]);
    println(weaker(buf[..])[0]);
}
