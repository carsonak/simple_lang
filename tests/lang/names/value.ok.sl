//@ rule: name.value
enum Color { Red, }
fun g(n: i64) -> i64 { return n; }
fun f() {
    const _b = Region();
    const _c = Color.Red;
    const _e = Option![i64].None;
    const n = g;
    _ = n(3);
}
