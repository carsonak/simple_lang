//@ rule: ref.signature
import std.collections as col;
struct W { v: *mut col.Vec![i64]; }
fun keep(dst: *mut col.Vec![str], s: str) { dst.push(s); }
fun first(src: *col.Vec![str]) -> str { return src[..][0]; }
fun copy(dst: *mut col.Vec![str], src: *col.Vec![str]) { dst.push(src[..][0]); }
fun fill(xs: []mut String) { xs[0] = String("new"); }
struct Source { data: []u8; fun read(self: *mut Self, into: []mut u8) { into[0] = self.data[0]; self.data = self.data[1..]; } }
struct Reader { src: *mut Source; fun read(self: *mut Self, into: []mut u8) { self.src.read(into); } }
fun weaker(s: []mut u8) -> []u8 { return s[..]; }
fun change(w: W) { w.v.push(7); w.v.push(8); }
struct Place { x: i64; name: String; }
fun x_of(p: *Place, near: str) -> *i64 { return p.x.&; }
fun main() {
    // Neither a number nor a list comes from a text, so the text may end.
    const at = Place.{ x: 4, name: String("a") };
    const x = x_of(at.&, f"text {1}" as str);
    var lists = col.HashMap![String, col.Vec![i64]]();
    _ = lists.insert(String("k1"), col.Vec![i64]());
    const list = lists.get(f"k{1}" as str);
    println(f"{x.*} {list.is_some()}");
    const s = String("inner");
    var d: col.Vec![str];
    {
        var v: col.Vec![str];
        keep(v.&mut, s[..]);
        copy(d.&mut, v.&);
        println(first(v.&));
    }
    println(d[..][0]);
    var a = [String("first"), String("second")];
    fill(a[..]);
    println(a[0][..]);
    var n: col.Vec![i64];
    change(W.{ v: n.&mut });
    // Both hold a `[]u8`, but do not keep the `[]mut u8` that they fill.
    var src = Source.{ data: "abc" as []u8 };
    var r = Reader.{ src: src.&mut };
    var buf: [1]u8;
    r.read(buf[..]);
    buf[0] += 1;
    r.read(buf[..]);
    println(weaker(buf[..])[0]);
}
