//@ rule: ref.change
//@ rule: ref.coroutine
// The fields of a variable are lent one by one.
import std.collections;
struct Inner { text: String; n: i64; }
struct S { xs: collections.Vec![i64]; a: String; b: String; inner: Inner; pair: (String, String); }
fun set(p: *mut i64, to: i64) { for i <- 0..to { p.* += i; } }
struct Two { a: i64; b: i64; }
fun main() {
    var s = S.{
        xs: collections.Vec.from([1, 2, 3]),
        a: String("a"),
        b: String("b"),
        inner: Inner.{ text: String("inner"), n: 0 },
        pair: (String("left"), String("right")),
    };
    s.a.push_str(s.b[..]);
    const p = s.a.&mut;
    s.b.push_str("x");
    s.inner.n += 1;
    p.push_str("y");
    println(f"{s.a} {s.b}");
    for x <- s.xs { s.inner.n += x; }
    const view = s.inner.text[..];
    s.inner.n *= 2;
    s.pair.0 = f"new {view}";
    s.pair.1.push_str(s.pair.0[..]);
    println(f"{view} {s.inner.n} {s.pair.1}");
    var two = Two.{ a: 0, b: 0 };
    const t = cor set(two.a.&mut, 10);
    const u = cor set(two.b.&mut, 5);
    wait t;
    wait u;
    println(two.a + two.b);
}
