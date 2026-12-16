//@ rule: name.value
import std.core;
enum Color { Red, }
fun g(n: i64) -> i64 { return n; }
fun f() {
    const b = Region();
    const c = Color.Red;
    const e = core.Option![i64].None;
    const n = g;
    _ = n(3);
}
