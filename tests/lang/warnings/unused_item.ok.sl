//@ rule: warn.unused_item
//@ flags: --deny-warnings
const LIMIT = 3;
const _SPARE = 4;
pub const SHARED = 5;
struct Point {
    x: i64;
    y: i64;
    pub z: i64;
    fun sum(self: *Self) -> i64 { return self.x + self.y; }
    fun _spare(self: *Self) -> i64 { return 0; }
    // Called by f-strings: never reported, nor are its parameters.
    fun fmt(self: *Self, out: *mut FmtBuf) { out.write_str("point"); }
}
pub interface Shape { fun area(self: *Self) -> i64; }
struct _Unused { n: i64; }
fun scaled(n: i64, _factor: i64) -> i64 { return n * LIMIT; }
pub fun shared(n: i64, factor: i64) -> i64 { return n; }
fun _lonely() {}
// A default may read an earlier parameter.
fun first(a: i64, b: i64 = a) -> i64 { return b; }
// `wait` is a keyword, and a name after a dot.
struct Job { n: i64; fun wait(self: *Self) -> i64 { return self.n; } }
fun main() {
    println(Job.{ n: 1 }.wait());
    const p = Point.{ x: 1, y: 2, z: 0 };
    println(p.sum() + scaled(2, 3));
    println(f"{p} {first(1)}");
}
