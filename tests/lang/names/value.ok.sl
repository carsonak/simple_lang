//@ rule: name.value
enum Color { Red, }
fun g(n: i64) -> i64 { return n; }
fun f() {
    const b = Region();
    const c = Color.Red;
    const e = Option![i64].None;
    const n = g;
    _ = n(3);
}
