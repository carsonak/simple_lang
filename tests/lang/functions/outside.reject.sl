//@ rule: fun.outside
import std.collections;
struct Point { x: i64; fun get(self: *Self) -> i64 { return self.x; } }
struct Pair![A, B] { a: A; b: B; }
struct Plain { n: i64; }
fun Point.get(self: *Self) -> i64 { return 1; }  //~ S0001
fun Point.set(self: *Self) {}
fun Point.set(self: *Self) {}  //~ S0001
fun Point.new() -> Self { return Point.{ x: 1 }; }  //~ S0049
fun Point.drop(self: *mut Self) {}  //~ S0049
fun Vec![T].sum(self: *Self) {}  //~ S0049
fun collections.Vec![T].sum(self: *Self) {}  //~ S0049
fun i64.twice(self: *Self) {}  //~ S0049
fun Pair.swap(self: *Self) {}  //~ S0009
fun Point![T].other(self: *Self) {}  //~ S0009
fun Pair![A: Ord, B].below(self: *Self, other: *Self) -> bool { return self.a < other.a; }
fun Pair![A, B].above(self: *Self, other: *Self) -> bool { return self.a > other.a; }  //~ S0028
fun f(c: *Pair![Plain, i64]) -> bool { return c.below(c); }  //~ S0008
fun needs![T](p: *Pair![T, i64]) -> bool { return p.below(p); }  //~ S0008
fun may![T: Ord](p: *Pair![T, i64]) -> bool { return p.below(p); }
