//@ rule: ref.change
struct Text { s: String; n: i64; }
struct Outer { inner: *mut Text; }
enum Shape { Name(String), Size(i64) }
fun parameter(t: *mut Text) {
    const s = t.s.as_str();
    t.s = String("b");
    println(s); //~ S0042
}
fun whole(t: *mut Text) {
    const n = t.n.&;
    const all = t.*.&;
    t.* = Text.{ s: String("c"), n: 2 };
    println(n.*); //~ S0042
    println(all.n); //~ S0042
}
fun element(xs: []mut String) {
    const s = xs[0].as_str();
    xs[1] = String("b");
    println(s); //~ S0042
}
fun deep(o: Outer) {
    const s = o.inner.s.as_str();
    o.inner.s = String("b");
    println(s); //~ S0042
}
fun variant(e: *mut Shape) {
    match e.* {
        Name(text) => {
            const s = text.as_str();
            e.* = Shape.Size(5);
            println(s); //~ S0042
        }
        Size(n) => {}
    }
}
struct Tree { kids: []mut Tree; names: [2]String; }
fun rows(t: *mut Tree) {
    for name <- t.names[..] { //~ S0042
        println(name);
        t.names = [String("a"), String("b")];
    }
    for name <- t.names[..] {
        t.names[0] = String("c");
        println(name); //~ S0042
    }
}
fun main() {
    var t = Text.{ s: String("a"), n: 1 };
    const p = t.&mut;
    const s = p.s.as_str();
    p.s = String("b");
    println(s); //~ S0042
}
