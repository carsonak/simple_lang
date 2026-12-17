//@ rule: fun.outside
import std.core;
interface Named { fun name(self: *Self) -> str; }
fun Point.sum(self: *Self) -> i64 { return self.x + self.y; }
struct Point { x: i64; y: i64; fun twice(self: *Self) -> i64 { return self.sum() * 2; } }
fun Point.name(self: *Self) -> str { return "point"; }
fun Point.grow(self: *mut Self, by: i64 = 1) { self.x += by; }
fun Point.origin() -> Self { return Point(); }
fun name_of![T: Named](it: *T) -> str { return it.name(); }

enum Light { Red, Green, }
fun Light.next(self: *Self) -> Light { return match self.* { Light.Red => Light.Green, Light.Green => Light.Red }; }

// The method names the parameters itself, here in the other order.
struct Pair![A, B] { a: A; b: B; }
fun Pair![B, A].first(self: *Self) -> *B { return self.a.&; }
fun Pair![A: Ord, B].is_below(self: *Self, other: *Self) -> bool { return self.a < other.a; }
fun Pair![A: Ord, B].with![C](self: *Self, c: C) -> Pair![A, C] { return Pair![A, C].{ a: self.a, b: move c }; }

// `Plain` cannot be ordered, so its pairs have no `is_below`.
struct Plain { n: i64; }
fun lowest![T: Ord](a: *Pair![T, str], b: *Pair![T, str]) -> bool { return a.is_below(b); }

fun main() {
    var p = Point.{ x: 1, y: 2 };
    p.grow(); p.grow(by: 3);
    println(f"{p.sum()} {p.twice()} {name_of(p.&)} {Point.origin().sum()}");
    println(f"{Light.Red.next()}");
    const a = Pair![i64, str].{ a: 1, b: "one" };
    const b = Pair![i64, str].{ a: 2, b: "two" };
    println(f"{a.first().*} {a.is_below(b.&)} {lowest(b.&, a.&)} {a.with(2.5).b}");
    const c = Pair![Plain, i64].{ a: Plain.{ n: 7 }, b: 1 };
    println(f"{c.first().n}");
}
