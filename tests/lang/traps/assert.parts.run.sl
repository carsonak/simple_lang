//@ rule: trap.assert
/// Both sides may be values that are compared by their parts.
struct Point { x: i64; name: String; }
fun point(x: i64) -> Point { return Point.{ x: x, name: String("a name that is not short") }; }
fun main() {
    const a = [1, 2];
    const b: []i64 = [1, 2];
    assert(a[..] == b);
    assert(b != a[..1]);
    assert(point(1) == point(1));
    assert((1, "a") < (1, "b"));
    const some: Option![i64] = Option.Some(3);
    assert(some == some);
    println("all hold");
}
