//@ rule: fun.constructor
import std.collections;
struct Point { x: i64; y: i64; }
struct Pair![A, B] { a: A; b: B; }
fun f() {
    _ = Point();
    _ = Point.{ x: 1, y: 2 };
    _ = Pair![i64, str]();
    _ = collections.Vec![i64]();
    _ = Region();
    _ = Chan![i64]();
    const t = cor g();
    _ = wait t;
}
fun g() -> i64 { return 3; }
