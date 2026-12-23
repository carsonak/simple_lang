//@ rule: warn.unused_item
//@ flags: --deny-warnings
const LIMIT = 3;
const SPARE = 4; //~ W0007
struct Point {
    x: i64;
    y: i64;
    z: i64;
    fun sum(self: *Self) -> i64 { return self.x + self.y; }
    fun spare(self: *Self) -> i64 { return 0; } //~ W0006
}
interface Shape { fun area(self: *Self) -> i64; } //~ W0006
struct Unused { n: i64; } //~ W0006
fun scaled(n: i64, factor: i64) -> i64 { return n * LIMIT; } //~ W0008
fun lonely() {} //~ W0006
struct Job { n: i64; fun wait(self: *Self) -> i64 { return self.n; } } //~ W0006
fun one() -> i64 { return 1; }
fun main() {
    println(wait cor one() + Job.{ n: 1 }.n);
    const p = Point.{ x: 1, y: 2, z: 3 };
    println(p.sum() + scaled(2, 3));
}
