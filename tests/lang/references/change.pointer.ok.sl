//@ rule: ref.change
struct Text { s: String; n: i64; }
struct Parser { data: []u8; at: usize; fun step(self: *mut Self) -> []u8 { const first = self.data[..1]; self.data = self.data[1..]; self.at += 1; return first; } }
struct Outer { inner: *mut Parser; }
fun other_part(t: *mut Text) { const s = t.s.as_str(); t.n = 5; println(s); }
fun deep(o: Outer) { const first = o.inner.data[..1]; o.inner.at = 2; o.inner.data = o.inner.data[1..]; println(first[0]); }
fun in_turn(xs: []mut i64) { for i, x <- xs { xs[i] = x * 2; } const a = xs[0]; xs[0] = xs[1]; xs[1] = a; }
fun main() {
    var t = Text.{ s: String("a"), n: 1 };
    other_part(t.&mut);
    const p = t.&mut;
    p.s = String("b");
    const s = p.s.as_str();
    println(s);
    var parser = Parser.{ data: "abc".as_bytes(), at: 0 };
    println(parser.step()[0]);
    deep(Outer.{ inner: parser.&mut });
    var n = [1, 2];
    in_turn(n[..]);
}
