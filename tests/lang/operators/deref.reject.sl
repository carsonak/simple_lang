//@ rule: op.deref
import std.core;
struct Twice { n: i64; op deref(self: *Self) -> i64 { return self.n; } } //~ S0060
struct Point { x: i64; }
fun main() {
    const r = core.Rc(Point.{ x: 1 });
    r.x = 2; //~ S0005
    const o = core.Owned(Point.{ x: 1 });
    o.x = 2; //~ S0005
    println(r.y); //~ S0030
    println(Point.{ x: 1 }.*); //~ S0013
}
